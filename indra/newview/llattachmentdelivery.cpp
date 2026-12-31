// SPDX-License-Identifier: GPL-3.0-or-later
#include "llviewerprecompiledheaders.h"

#include "llattachmentdelivery.h"
#include "llagent.h"
#include "llthread.h"
#include "llviewercontrol.h"
#include "llviewerjointattachment.h"
#include "llviewerobjectlist.h"
#include "llviewerregion.h"
#include "llvocache.h"
#include "llvoavatar.h"
#include "llvoavatarself.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>

namespace LLAttachmentDelivery
{
namespace
{
using StartupClock = std::chrono::steady_clock;

struct Wearer
{
    const LLVOAvatar* instance = nullptr; // compare only, resolve live objects through gObjectList
    LLViewerRegion* outfitRegion = nullptr;
    U32 revision = 0;
    Outfit outfit;
};

const LLViewerObject* attachmentWearer(const LLViewerObject& root)
{
    if (root.isOrphaned()) return nullptr;
    const auto* parent = static_cast<const LLViewerObject*>(root.getParent());
    return parent && parent->isAvatar() && !parent->isDead() && parent->getRegion() == root.getRegion()
        ? parent : nullptr;
}

struct Session
{
    // LLFrameTimer is advanced by the viewer, so measure stalls with a
    // monotonic clock that also advances during display and socket waits.
    using Clock = StartupClock;
    LLViewerRegion* interestRegion = nullptr; // current visit only, cleared on departure
    Clock::time_point nextInterestCheck{};
    std::map<LLUUID, Wearer> people;

    struct ChildMiss
    {
        LLUUID root;
        LLUUID wearer;
        U32 rootLocalID;
        Clock::time_point expires{};
    };
    static constexpr size_t max_pending = 64;
    static constexpr size_t max_deferred = 256;
    LLViewerRegion* childRegion = nullptr;
    Clock::time_point nextChildBatch{};
    std::map<U32, ChildMiss> deferredChildren;
    std::map<U32, ChildMiss> childMisses;

    void clearChildRequests()
    {
        if (childRegion) childRegion->clearDeferredAttachmentOrphans();
        childRegion = nullptr;
        deferredChildren.clear();
        childMisses.clear();
        nextChildBatch = {};
    }

    bool validateChild(LLViewerRegion& region, U32 id, const ChildMiss& miss)
    {
        const auto* root = gObjectList.findObject(miss.root);
        if (!root || root->isDead() || !root->isAttachment() || root->isHUDAttachment() ||
            root->getRegion() != &region || root->getLocalID() != miss.rootLocalID ||
            gObjectList.isAttachmentBlocked(miss.root, false)) return false;

        const auto* wearer = attachmentWearer(*root);
        if (!wearer || wearer->getID() != miss.wearer ||
            gObjectList.isAttachmentBlocked(miss.wearer, true)) return false;

        // Reject invalidated, reparented or since restored cache entries.
        auto* entry = region.getCacheEntry(id, false);
        if (entry && (!entry->isValid() || entry->getParentID() != miss.rootLocalID || entry->getEntry()))
        {
            return false;
        }

        const auto& host = region.getHost();
        LLUUID child;
        gObjectList.getUUIDFromLocal(child, id, host.getAddress(), host.getPort());
        return child.isNull() || (!gObjectList.findObject(child) && !gObjectList.isAttachmentBlocked(child, false));
    }

    bool checkChildren(LLViewerRegion& region, Clock::time_point now)
    {
        if (childRegion != gAgent.getRegion())
        {
            clearChildRequests();
            return false;
        }
        if (childRegion != &region || now < nextChildBatch || !region.isAlive()) return false;
        nextChildBatch = now + std::chrono::seconds(1);

        for (auto it = childMisses.begin(); it != childMisses.end();)
        {
            if (it->second.expires <= now || !validateChild(region, it->first, it->second))
                it = childMisses.erase(it);
            else
                ++it;
        }

        unsigned remaining = 4;
        for (auto it = deferredChildren.begin(); it != deferredChildren.end();)
        {
            if (!validateChild(region, it->first, it->second))
            {
                it = deferredChildren.erase(it);
                continue;
            }
            if (childMisses.size() >= max_pending || !remaining)
            {
                ++it;
                continue;
            }

            region.addCacheMissFull(it->first);
            it->second.expires = now + std::chrono::seconds(30);
            childMisses.insert(deferredChildren.extract(it++));
            --remaining;
        }
        return deferredChildren.size() < max_deferred;
    }

    // Check delivery against the live scene. Baking and elapsed time
    // cannot establish whether the simulator supplied the requested roots.
    // Never walk linked children or depend on the profiling window here.
    static bool missingRoots(LLVOAvatar& av, const Outfit& outfit)
    {
        const auto& points = av.mAttachmentPoints;
        // Remote avatars omit HUD joints. Only real, non-HUD slots are
        // deliverable. Zero means the simulator has yet to name the point.
        std::array<S32, 256> required{};
        auto visible = [&](const auto& joint)
        {
            return joint != points.end() && joint->first > 0 && static_cast<size_t>(joint->first) < required.size() &&
                   joint->second && !joint->second->getIsHUDAttachment();
        };
        S32 total = 0;
        for (const auto& [id, point] : outfit.tasks)
        {
            auto joint = points.find(point);
            if (point && !visible(joint)) continue;
            auto* root = gObjectList.findObject(id);
            const bool live = root && !root->isDead() && root->getRegion() == av.getRegion() &&
                              root->getParent() == &av;
            if (live && !point)
            {
                for (joint = points.begin(); joint != points.end(); ++joint)
                    if (visible(joint) && joint->second->isObjectAttached(root)) break;
            }
            if (!live || joint == points.end() || (point && !joint->second->isObjectAttached(root)))
            {
                if (gObjectList.isAttachmentBlocked(id, false)) continue;
                return true;
            }
            if (!outfit.unnamed.empty())
            {
                ++required[joint->first];
                ++total;
            }
        }
        // Unnamed slots consume distinct attachments at their stated point.
        // Use the total only for slots with neither a point nor a UUID.
        bool unknown = false;
        for (U8 point : outfit.unnamed)
        {
            if (point)
            {
                const auto joint = points.find(point);
                if (!visible(joint)) continue;
                if (++required[point] > joint->second->getNumObjects()) return true;
            }
            else unknown = true;
            ++total;
        }
        return unknown && av.getAttachmentCount() < total;
    }

    void checkInterest(Clock::time_point now)
    {
        constexpr auto interval = std::chrono::seconds(120);
        auto* region = gAgent.getRegion();
        if (!gAgent.interestList360Enabled() || !region || !region->isAlive() ||
            !region->capabilitiesReceived() || !isAgentAvatarValid() || !gAgentAvatarp->isFullyLoaded())
        {
            interestRegion = nullptr;
            return;
        }
        if (interestRegion != region)
        {
            interestRegion = region;
            nextInterestCheck = now + interval;
            return;
        }
        if (now < nextInterestCheck) return;
        // One opportunity per interval, even after a stall or failed submit.
        nextInterestCheck = now + interval;
        if (!region->isCapabilityAvailable("InterestList")) return;
        if (!region->interestList360Ready())
        {
            // At most one retry per deadline. A pending POST is coalesced.
            region->updateInterestListMode();
            return;
        }
        // Preserve mode negotiation, manual resets and targeted child recovery.
        static LLCachedControl<bool> periodic_reset(gSavedSettings, "AutomaticAttachmentInterestReset");
        if (!periodic_reset) return;
        for (const auto& [id, person] : people)
        {
            auto* live = gObjectList.findObject(id);
            if (!live || live != person.instance || live->isDead() || live->getRegion() != region) continue;
            auto* av = live->asAvatar();
            const bool pending = person.outfitRegion == region
                ? missingRoots(*av, person.outfit)
                : !av->isFullyLoaded();
            if (!pending || gObjectList.isAttachmentBlocked(id, true)) continue;
            region->resetInterestList();
            return;
        }
    }
};

std::unique_ptr<Session> session;

Wearer* lookup(LLVOAvatar& avatar)
{
    auto it = session->people.find(avatar.getID());
    return it != session->people.end() && it->second.instance == &avatar ? &it->second : nullptr;
}
}

void start()
{
    session = std::make_unique<Session>();
}

void arrive(LLVOAvatar& avatar)
{
    if (!session || avatar.isSelf() || avatar.isUIAvatar() || avatar.isControlAvatar() ||
        avatar.mIsDummy || avatar.isDead() || lookup(avatar)) return;
    auto [it, inserted] = session->people.try_emplace(avatar.getID());
    Wearer& person = it->second;
    if (!inserted)
    {
        // A replacement may register before its predecessor's markDead.
        person = Wearer{};
    }
    person.instance = &avatar;
}

void appearance(LLVOAvatar& avatar, Outfit&& outfit)
{
    arrive(avatar);
    if (!session) return;
    auto* person = lookup(avatar);
    if (!person) return;
    std::sort(outfit.unnamed.begin(), outfit.unnamed.end());
    if (person->revision && person->outfitRegion == avatar.getRegion() && person->outfit == outfit)
    {
        return;
    }
    person->outfitRegion = avatar.getRegion();
    ++person->revision;
    person->outfit = std::move(outfit);
}

bool pendingOutfit(LLVOAvatar& avatar)
{
    if (!session || avatar.isSelf() || avatar.isUIAvatar() || avatar.isControlAvatar() ||
        avatar.mIsDummy || avatar.isDead()) return false;
    const Wearer* person = lookup(avatar);
    // No accepted appearance for this instance and region is different from
    // an accepted appearance with an empty list.
    return !person || !person->revision || !person->outfitRegion ||
           person->outfitRegion != avatar.getRegion() || Session::missingRoots(avatar, person->outfit);
}

void depart(LLVOAvatar& avatar)
{
    if (!on_main_thread() || !session) return;
    auto* person = lookup(avatar);
    if (!person) return;
    session->people.erase(avatar.getID());
}

void crossing(LLVOAvatar& avatar)
{
    if (!on_main_thread() || !session) return;
    if (auto* person = lookup(avatar))
    {
        if (!person->outfitRegion) return;
        // The same C++ avatar can visit the same region twice. Only an
        // accepted appearance in the new visit can authorize requests.
        person->outfitRegion = nullptr;
    }
}

// Return false only when the caller should keep the child in its orphan list.
bool recoverCachedChild(const LLViewerObject& root, U32 child_id)
{
    auto* region = root.getRegion();
    if (!session || !region || region != gAgent.getRegion() || !child_id || child_id == root.getLocalID() ||
        root.isDead() || !root.isAttachment() || root.isHUDAttachment()) return true;
    const auto* wearer = attachmentWearer(root);
    if (!wearer && !root.isOrphaned()) return true;
    if (session->childRegion != region)
    {
        session->clearChildRequests();
        session->childRegion = region;
    }

    const LLUUID wearer_id = wearer ? wearer->getID() : LLUUID::null;
    const auto same_child = [&](const Session::ChildMiss& miss)
    {
        return miss.root == root.getID() && miss.rootLocalID == root.getLocalID() && miss.wearer == wearer_id;
    };
    const auto sent = session->childMisses.find(child_id);
    if (sent != session->childMisses.end())
    {
        if (same_child(sent->second)) return true;
        session->childMisses.erase(sent);
    }
    const auto waiting = session->deferredChildren.find(child_id);
    if (waiting != session->deferredChildren.end())
    {
        if (same_child(waiting->second)) return true;
        session->deferredChildren.erase(waiting);
    }

    // A filtered avatar may never arrive. Leave its children in the region's
    // orphan list until addChild revisits the root with a known wearer.
    if (wearer_id.isNull() || session->deferredChildren.size() >= Session::max_deferred) return false;
    session->deferredChildren.try_emplace(child_id, Session::ChildMiss{ root.getID(), wearer_id, root.getLocalID() });
    return true;
}

void forgetCachedChild(LLViewerRegion& region, U32 child_id)
{
    if (!session || session->childRegion != &region) return;
    session->deferredChildren.erase(child_id);
    session->childMisses.erase(child_id);
    region.forgetDeferredAttachmentOrphan(child_id);
}

void flushCachedChildren(LLViewerRegion& region)
{
    if (session && session->checkChildren(region, Session::Clock::now()))
        region.retryDeferredAttachmentOrphans();
}

void leaveRegion(LLViewerRegion* region)
{
    if (!on_main_thread() || !session || !region) return;
    if (session->interestRegion == region) session->interestRegion = nullptr;
    if (session->childRegion == region) session->clearChildRequests();
    for (auto& [id, person] : session->people)
    {
        if (person.outfitRegion != region) continue;
        person.outfitRegion = nullptr;
    }
}

void restartInterestClock()
{
    // A round trip or an off/on toggle can happen between frames.
    if (session) session->interestRegion = nullptr;
}

void changeRegion()
{
    restartInterestClock();
    if (session) session->clearChildRequests();
}

void tick(bool in_world)
{
    if (!session) return;
    const auto at = Session::Clock::now();
    if (in_world) session->checkInterest(at);
}

void finish()
{
    if (!session) return;
    session.reset();
}
}
