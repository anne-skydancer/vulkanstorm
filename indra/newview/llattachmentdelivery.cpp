// SPDX-License-Identifier: GPL-3.0-or-later
#include "llviewerprecompiledheaders.h"

#include "llattachmentdelivery.h"
#include "llagent.h"
#include "llthread.h"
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
    if (root.isDead() || !root.isAttachment() || root.isHUDAttachment()) return nullptr;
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
        Clock::time_point expires;
        bool sent = false;
    };
    LLViewerRegion* childRegion = nullptr;
    Clock::time_point nextChildBatch{};
    std::map<U32, ChildMiss> childMisses;

    void clearChildRequests()
    {
        childRegion = nullptr;
        childMisses.clear();
        nextChildBatch = {};
    }

    void checkChildren(LLViewerRegion& region, Clock::time_point now)
    {
        if (childRegion != gAgent.getRegion())
        {
            clearChildRequests();
            return;
        }
        if (childRegion != &region || childMisses.empty() || now < nextChildBatch || !region.isAlive()) return;
        nextChildBatch = now + std::chrono::seconds(1);
        std::erase_if(childMisses, [&](const auto& entry) { return entry.second.expires <= now; });
        unsigned remaining = 4;
        for (auto it = childMisses.begin(); it != childMisses.end();)
        {
            const U32 id = it->first;
            auto& miss = it->second;
            const auto* root = gObjectList.findObject(miss.root);
            if (!root || root->getRegion() != childRegion || root->getLocalID() != miss.rootLocalID)
            {
                it = childMisses.erase(it);
                continue;
            }
            const auto* wearer = attachmentWearer(*root);
            if (!wearer || wearer->getID() != miss.wearer || gObjectList.isAttachmentBlocked(miss.wearer, true) ||
                gObjectList.isAttachmentBlocked(root->getID(), false))
            {
                it = childMisses.erase(it);
                continue;
            }

            // Reject invalidated, reparented or since restored cache entries.
            auto* entry = region.getCacheEntry(id, false);
            if (entry && (!entry->isValid() || entry->getParentID() != miss.rootLocalID || entry->getEntry()))
            {
                it = childMisses.erase(it);
                continue;
            }

            const auto& host = childRegion->getHost();
            LLUUID child;
            gObjectList.getUUIDFromLocal(child, id, host.getAddress(), host.getPort());
            if (child.notNull() && (gObjectList.findObject(child) || gObjectList.isAttachmentBlocked(child, false)))
            {
                it = childMisses.erase(it);
                continue;
            }
            if (miss.sent) { ++it; continue; }
            childRegion->addCacheMissFull(id);
            miss.sent = true;
            ++it;
            if (--remaining == 0) break;
        }
    }

    // Check delivery against the live scene. Decloud can time out with a
    // bare avatar, and local baking can continue after every root arrived.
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

void recoverCachedChild(const LLViewerObject& root, U32 child_id)
{
    auto* region = root.getRegion();
    if (!session || !region || region != gAgent.getRegion() || !child_id || child_id == root.getLocalID()) return;
    const auto* wearer = attachmentWearer(root);
    if (!wearer) return;
    if (session->childRegion != region)
    {
        session->clearChildRequests();
        session->childRegion = region;
    }
    constexpr size_t max_pending = 64;
    const auto existing = session->childMisses.find(child_id);
    if (existing != session->childMisses.end())
    {
        if (existing->second.root == root.getID() && existing->second.rootLocalID == root.getLocalID() &&
            existing->second.wearer == wearer->getID()) return;
        session->childMisses.erase(existing);
    }
    if (session->childMisses.size() >= max_pending) return;
    session->childMisses.try_emplace(child_id,
        Session::ChildMiss{ root.getID(), wearer->getID(), root.getLocalID(),
                            Session::Clock::now() + std::chrono::seconds(30) });
}

void forgetCachedChild(const LLViewerRegion& region, U32 child_id)
{
    if (!session || session->childRegion != &region) return;
    session->childMisses.erase(child_id);
}

void flushCachedChildren(LLViewerRegion& region)
{
    if (session) session->checkChildren(region, Session::Clock::now());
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
