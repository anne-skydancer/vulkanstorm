// SPDX-License-Identifier: GPL-3.0-or-later
#include "llviewerprecompiledheaders.h"

#include "llattachmentdelivery.h"
#include "llagent.h"
#include "llattachmentintake.h"
#include "llattachmentpresentation.h"
#include "llattachmenttiming.h"
#include "llattachmenttraffic.h"
#include "lldatapacker.h"
#include "lldrawable.h"
#include "llframetimer.h"
#include "llmeshrepository.h"
#include "llthread.h"
#include "llviewercamera.h"
#include "llviewerjointattachment.h"
#include "llviewerobjectlist.h"
#include "llviewerregion.h"
#include "llvoavatar.h"
#include "llvoavatarself.h"
#include "llvocache.h"
#include "llvovolume.h"
#include "message.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string_view>
#include <list>
#include <memory>
#include <sstream>
#include <unordered_map>

namespace LLAttachmentDelivery
{
namespace
{
// Keep only recent evidence for objects that may precede their appearance.
// The live scene and the accepted outfit remain authoritative after eviction.
constexpr size_t MAX_RECEIPTS = 65536;
constexpr size_t MAX_TRANSITIONS = 2048;

enum class Stage : U8
{
    Provisional, Filtered, Unobserved, Received, Waiting, Parent, Joint, Point,
    Drawable, Demand, Geometry, Unavailable, Skin, FailedSkin, Placeholder,
    NoMesh, Usable, Count
};
constexpr const char* names[] = {
    "provisional", "filtered", "unobserved", "received", "waiting", "parent", "joint", "point",
    "drawable", "demand", "geometry", "unavailable", "skin", "failed_skin", "placeholder",
    "no_mesh", "usable"
};
using Counts = std::array<U32, static_cast<size_t>(Stage::Count)>;
static_assert(std::size(names) == std::tuple_size_v<Counts>);

// Keep a bounded history before the first outfit and across scene retirement.
// No per-packet allocations or UUID output. Each home slot has a loss
// marker so an eviction cannot turn missing evidence into a negative finding.
constexpr const char* steps[] = {
    "full", "compressed", "cache_hit", "replay", "bad_pcode", "cache_order",
    "live_order", "duplicate", "active_cache", "valid_cache", "blocked",
    "ignored_dead", "create_failed", "created", "local_mesh", "accepted",
    "unparented", "removed", "cache_removed", "replaced"
};
static_assert(std::size(steps) == static_cast<size_t>(Step::Count) && std::size(steps) <= 32);
using StartupClock = std::chrono::steady_clock;

U32 startupMs(StartupClock::time_point epoch)
{
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(StartupClock::now() - epoch).count();
    return ms >= 0 && ms < U32_MAX ? static_cast<U32>(ms) : U32_MAX;
}

struct Evidence
{
    LLViewerRegion* region = nullptr;
    LLUUID id;
    U64 first = 0, last = 0;
    U32 local = 0, mask = 0;
    Step latest = Step::Full;
    bool changedLocal = false;
    U32 firstPairMs = U32_MAX;
};

struct History
{
    static constexpr size_t CAPACITY = 65536, PROBES = 64;
    std::array<Evidence, CAPACITY> entries;
    std::array<bool, CAPACITY> lost{};
    U64 serial = 0, evictions = 0;
    std::array<U64, static_cast<size_t>(Unkeyed::Count)> unattributed{};

    // Double hashing keeps unrelated colliding IDs from fighting for a
    // handful of slots. With a power-of-two table the stride must be odd.
    Evidence* locate(LLViewerRegion* region, const LLUUID& id)
    {
        const size_t hash = std::hash<LLUUID>{}(id);
        const size_t stride = (hash / CAPACITY) | 1;
        Evidence* candidate = nullptr;
        for (size_t i = 0; i < PROBES; ++i)
        {
            Evidence& entry = entries[(hash + i * stride) % CAPACITY];
            if (entry.region == region && entry.id == id) return &entry;
            if (!candidate || (candidate->region && (!entry.region || entry.last < candidate->last)))
                candidate = &entry;
            // A forgotten region leaves a hole. Continue past it to avoid
            // duplicating another region's evidence further along this chain.
            if (!entry.last) break;
        }
        return candidate;
    }

    void record(LLViewerRegion* region, U32 local, const LLUUID& id, Step step,
                const StartupClock::time_point* startup = nullptr)
    {
        Evidence* slot = locate(region, id);
        if (slot->region != region || slot->id != id)
        {
            if (slot->region)
            {
                lost[std::hash<LLUUID>{}(slot->id) % CAPACITY] = true;
                ++evictions;
            }
            *slot = Evidence{};
            slot->region = region;
            slot->id = id;
            slot->local = local;
            slot->first = serial + 1;
        }
        else if (slot->local != local)
        {
            // Merely decoding (or rejecting) an older ID must not change
            // which live slot owns a later retirement.
            if (step == Step::Removed || step == Step::CacheRemoved || step == Step::Replaced) return;
            slot->changedLocal = true;
            if (step == Step::Accepted || step == Step::Created || step == Step::Unparented)
                slot->local = local;
        }
        // Timestamp the first decoded pair, even before an appearance. A
        // local replay, adoption or retirement alone is not network evidence.
        if (startup && slot->firstPairMs == U32_MAX &&
            (step == Step::Full || step == Step::Compressed || step == Step::CacheHit))
            slot->firstPairMs = startupMs(*startup);
        slot->last = ++serial;
        slot->latest = step;
        slot->mask |= 1u << static_cast<U8>(step);
    }

    void forget(LLViewerRegion* region)
    {
        bool empty = true;
        for (auto& entry : entries)
        {
            if (entry.region == region) entry.region = nullptr;
            else if (entry.region) empty = false;
        }
        // Avoid long probe chains when the next world loads in this session.
        if (empty)
        {
            for (auto& entry : entries) entry.last = 0;
            // Keep loss markers until session end. Other regions may still have missing evidence.
        }
    }
};

static_assert(sizeof(History) <= 4 * 1024 * 1024);

// For unobserved, received and filtered roots, last_* is exclusive. seen_*
// flags overlap and survive an immediate rejection, removal or slot reuse.
struct Gaps
{
    std::array<U32, std::size(steps)> seen{}, last{};
    U32 absent = 0, uncertain = 0, before = 0, priorOnly = 0, moved = 0;

    void add(History& history, LLViewerRegion* region, const LLUUID& id, U64 announced)
    {
        const auto& entry = *history.locate(region, id);
        if (!region || entry.region != region || entry.id != id)
        {
            if (history.lost[std::hash<LLUUID>{}(id) % History::CAPACITY]) ++uncertain;
            else ++absent;
            return;
        }
        before += entry.first <= announced;
        priorOnly += entry.last <= announced;
        moved += entry.changedLocal;
        ++last[static_cast<size_t>(entry.latest)];
        for (size_t i = 0; i < seen.size(); ++i)
            if (entry.mask & (1u << i)) ++seen[i];
    }

    void print(std::ostream& out) const
    {
        out << " gap_absent=" << absent << " gap_uncertain=" << uncertain
            << " gap_before=" << before << " gap_prior_only=" << priorOnly << " gap_moved=" << moved;
        for (size_t i = 0; i < seen.size(); ++i)
        {
            if (seen[i]) out << " seen_" << steps[i] << '=' << seen[i];
            if (last[i]) out << " last_" << steps[i] << '=' << last[i];
        }
    }
};

struct Object
{
    LLUUID id, asset;
    LLViewerRegion* region = nullptr; // identity only, removed before region destruction
    U32 local = 0, parent = 0, packet = 0;
    S32 lod = -1;
    U8 routes = 0;
    bool waiting = false;
    // The accepted wire parent is distinct from a later orphan wait or a
    // local adoption. A request belongs to this particular slot occupant.
    U32 acceptedParent = 0;
    bool requested = false;
    bool claimed = false;
};

struct Root
{
    U32 alias = 0;
    Stage stage = Stage::Count;
    U8 routes = 0;
    bool associated = false;
    U32 children = 0;
};

struct Wearer
{
    const LLVOAvatar* instance = nullptr; // compare only, resolve live objects through gObjectList
    LLViewerRegion* outfitRegion = nullptr;
    U32 alias = 0, revision = 0, lastSample = 0;
    U64 announced = 0;
    F64 entered = 0, next = 0;
    Outfit outfit;
    std::map<LLUUID, Root> roots;
    Counts counts{};
    bool loginVisit = false, positioned = false;
    U32 firstPairMs = U32_MAX;
    bool timingUncertain = false;
    U32 registeredMs = 0, firstRigMs = U32_MAX;
    U32 firstMatchMs = U32_MAX, firstChildMs = U32_MAX, completeMs = U32_MAX;
    U32 pairMs = U32_MAX;
};

struct Transition
{
    U32 wearer, revision, root;
    F64 time;
    Stage stage;
    U8 routes;
};

// All offsets use the same local east/north/up axes, even after turning.
// The precise origin stays in memory. Never print world or region positions.
struct LoginView
{
    LLVector3d origin;
    LLViewerRegion* region = nullptr;
    bool anchored = false;

    static bool validDirection(const LLVector3& dir)
    {
        const auto length2 = dir * dir;
        return length2 > 0.99 && length2 < 1.01;
    }

    static void direction(std::ostream& out, const LLVector3& dir)
    {
        out << " look_e=" << std::lround(dir.mV[0] * 1000)
            << " look_n=" << std::lround(dir.mV[1] * 1000)
            << " look_u=" << std::lround(dir.mV[2] * 1000);
    }

    bool sample(std::ostream& out, const LLVOAvatar& av, const LLViewerCamera& camera) const
    {
        if (av.mDrawable.isNull() || av.mDrawable->isDead() || av.mDrawable->getGeneration() < 0 ||
            av.isDead() || av.isOrphaned() || !validDirection(camera.getAtAxis())) return false;
        const auto position = gAgent.getPosGlobalFromAgent(av.mDrawable->getWorldPosition()) - origin;
        const auto eye = gAgent.getPosGlobalFromAgent(camera.getOrigin()) - origin;
        for (int i = 0; i < 3; ++i)
        {
            if (!(std::abs(position.mdV[i]) <= 4096 && std::abs(eye.mdV[i]) <= 4096)) return false;
        }
        out << " east_dm=" << std::lround(position.mdV[0] * 10)
            << " north_dm=" << std::lround(position.mdV[1] * 10)
            << " up_dm=" << std::lround(position.mdV[2] * 10)
            << " eye_e_dm=" << std::lround(eye.mdV[0] * 10)
            << " eye_n_dm=" << std::lround(eye.mdV[1] * 10)
            << " eye_u_dm=" << std::lround(eye.mdV[2] * 10);
        direction(out, camera.getAtAxis());
        return true;
    }
};

struct Session
{
    // LLFrameTimer is advanced by the viewer, so measure stalls with a
    // monotonic clock that also advances during display and socket waits.
    using Clock = StartupClock;
    LoginView login;
    LLViewerRegion* interestRegion = nullptr; // current visit only, cleared on departure
    Clock::time_point nextInterestCheck{};
    Clock::time_point startup{}, previousTick{}, displayStart{};
    bool started = false, measuring = false, profiling = false;
    LLAttachmentTiming::Window timing;
    // The existing tracker has already validated each selected pair. These
    // counts describe that moment, before merging with ordinary cache misses.
    U32 selectedLive = 0, selectedCached = 0, selectedWaiting = 0;
    U32 selectedNoParent = 0, selectedNoDrawable = 0;
    U32 second = 0, frames = 0, displays = 0;
    U64 maxTickUs = 0, maxDisplayUs = 0, displayUs = 0;

    void report(Clock::time_point now, bool finish)
    {
        if (!started) return;
        using namespace std::chrono;
        const auto elapsed = static_cast<U32>(duration_cast<seconds>(now - startup).count());
        if (!finish && elapsed < second + (profiling ? 1u : 10u)) return;
        second = elapsed;
        if (gMessageSystem) gMessageSystem->reportAttachmentIntake(second, finish);
        LLAttachmentTraffic::report(second, finish);
        if (profiling)
        {
            timing.report(second, finish);
            if (selectedLive || selectedCached)
                LL_INFOS("AttachmentDelivery") << "selection second=" << second
                    << " live=" << selectedLive << " cached_only=" << selectedCached
                    << " waiting=" << selectedWaiting << " no_parent=" << selectedNoParent
                    << " no_drawable=" << selectedNoDrawable << LL_ENDL;
            selectedLive = selectedCached = selectedWaiting = selectedNoParent = selectedNoDrawable = 0;
        }
        LL_INFOS("AttachmentDelivery") << "window second=" << second
            << " elapsed_ms=" << duration_cast<milliseconds>(now - startup).count()
            << " finish=" << static_cast<U32>(finish) << " ticks=" << frames
            << " max_tick_us=" << maxTickUs << " displays=" << displays
            << " display_us=" << displayUs << " max_display_us=" << maxDisplayUs << LL_ENDL;
        frames = displays = 0;
        maxTickUs = maxDisplayUs = displayUs = 0;
        // Preserve the original login-only spatial sample separately.
        if (finish || second >= 90) measuring = false;
        if (profiling && (finish || second >= LLAttachmentIntake::ProfileSeconds))
        {
            LLAttachmentPresentation::stop();
            profiling = false;
        }
    }

    History history;
    // One slot and one lookup per object. Move the node, without copying
    // it, out of the discardable pre-appearance FIFO while a list needs it.
    std::list<Object> objects, claimed;
    std::unordered_map<LLUUID, std::list<Object>::iterator> byID;
    std::unordered_map<LLViewerRegion*, std::unordered_map<U32, LLUUID>> slots;
    std::map<LLUUID, Wearer> people;
    // Reverse index into current accepted outfits. A task UUID can be named
    // by different appearances during a handoff. Never guess which one owns it.
    std::unordered_multimap<LLUUID, LLUUID> wearersByTask;
    struct Pending
    {
        U32 cursor = 0;
        bool scanning = false, rescan = false;
        // FIFO order decides service only. The simulator's address is
        // resolved independently of position, immediately before sending.
        std::list<LLUUID> tasks;
        std::unordered_map<LLUUID, std::list<LLUUID>::iterator> queued;

        void push(const LLUUID& id)
        {
            if (queued.contains(id)) return;
            tasks.push_back(id);
            queued.emplace(id, std::prev(tasks.end()));
        }

        void cancel(const LLUUID& id)
        {
            auto it = queued.find(id);
            if (it == queued.end()) return;
            tasks.erase(it->second);
            queued.erase(it);
        }
    };
    std::unordered_map<LLViewerRegion*, Pending> ready;
    U64 addressed = 0;
    U64 livePairs = 0, cachedPairs = 0;
    LLUUID cursor;
    U32 entered = 0, departed = 0, aliases = 0, evictions = 0;
    U64 transitions = 0;
    std::array<Transition, MAX_TRANSITIONS> recent{};
    const F64 startTime = LLFrameTimer::getElapsedSeconds();

    Object* find(const LLUUID& id)
    {
        auto it = byID.find(id);
        return it == byID.end() ? nullptr : &*it->second;
    }

    void wake(const Object& obj)
    {
        if (obj.acceptedParent && !obj.requested && wearersByTask.contains(obj.id))
            ready[obj.region].push(obj.id);
    }

    void locate(const LLUUID& id, LLViewerRegion* region)
    {
        if (!region) return;
        if (const auto* obj = find(id))
        {
            if (obj->region == region) wake(*obj);
            return;
        }
        auto& pending = ready[region];
        if (gObjectList.findObject(id)) pending.push(id);
        // All missing tasks share a single walk. A task added mid-walk
        // may be behind the cursor, so allow one more pass for that cohort.
        if (pending.scanning && pending.cursor) pending.rescan = true;
        pending.scanning = true;
    }

    void wakeOutfit(const Wearer& person)
    {
        for (const auto& [id, point] : person.outfit.tasks)
        {
            if (!point) continue;
            if (auto* obj = find(id)) wake(*obj);
            else if (person.outfitRegion && gObjectList.findObject(id))
                ready[person.outfitRegion].push(id);
        }
    }

    void trimUnclaimed()
    {
        if (objects.size() > MAX_RECEIPTS)
        {
            erase(objects.front().id);
            ++evictions;
        }
    }

    void unsubscribe(const LLUUID& wearer, const Outfit& outfit)
    {
        for (const auto& [id, point] : outfit.tasks)
        {
            if (!point) continue;
            auto [it, end] = wearersByTask.equal_range(id);
            while (it != end)
            {
                if (it->second == wearer) it = wearersByTask.erase(it);
                else ++it;
            }
            if (!wearersByTask.contains(id))
            {
                if (auto* obj = find(id))
                {
                    if (auto r = ready.find(obj->region); r != ready.end()) r->second.cancel(id);
                    if (obj->claimed)
                    {
                        objects.splice(objects.end(), claimed, byID.at(id));
                        obj->claimed = false;
                        trimUnclaimed();
                    }
                }
            }
        }
    }

    void erase(const LLUUID& id)
    {
        auto it = byID.find(id);
        if (it == byID.end()) return;
        const auto obj = it->second;
        if (auto r = ready.find(obj->region); r != ready.end()) r->second.cancel(id);
        auto region = slots.find(obj->region);
        if (region != slots.end())
        {
            region->second.erase(obj->local);
            if (region->second.empty()) slots.erase(region);
        }
        (obj->claimed ? claimed : objects).erase(obj);
        byID.erase(it);
    }

    Object& track(LLViewerRegion* region, U32 local, const LLUUID& id)
    {
        if (Object* prev = find(id))
        {
            if (prev->region == region && prev->local == local) return *prev;
            history.record(prev->region, prev->local, id, Step::Replaced);
            erase(id);
        }
        auto reg = slots.find(region);
        if (reg != slots.end())
        {
            auto slot = reg->second.find(local);
            if (slot != reg->second.end())
            {
                history.record(region, local, slot->second, Step::Replaced);
                erase(slot->second);
            }
        }
        const bool current = wearersByTask.contains(id);
        auto& list = current ? claimed : objects;
        Object& obj = list.emplace_back();
        obj.claimed = current;
        obj.id = id;
        obj.region = region;
        obj.local = local;
        byID.emplace(id, std::prev(list.end()));
        slots[region][local] = id;
        trimUnclaimed();
        return obj;
    }

    // All reads are on the viewer thread. Do not call hasPendingAttachedMeshes:
    // that method also promotes LOD and may start more work.
    Stage part(LLViewerObject& object)
    {
        if (object.mDrawable.isNull()) return Stage::Drawable;
        auto* volume = object.mDrawable->getVOVolume();
        const auto* mesh = object.getVolume();
        if (!volume || !mesh) return Stage::Geometry;
        if (!mesh->getParams().isMeshSculpt()) return Stage::Unavailable;
        const auto& id = mesh->getParams().getSculptID();
        if (mesh->isMeshAssetUnavaliable()) return Stage::Unavailable;
        if (!mesh->isMeshAssetLoaded())
        {
            const Object* observed = find(object.getID());
            return observed && observed->asset == id && observed->lod >= 0 ?
                Stage::Geometry : Stage::Demand;
        }
        const auto* skin = volume->getSkinInfo();
        if (skin && (skin->mMeshID != id || skin->mJointNames.empty() ||
                     skin->mJointNames.size() != skin->mInvBindMatrix.size())) return Stage::Skin;
        if (!skin)
        {
            if (!volume->isSkinInfoUnavaliable() || !gMeshRepo.hasHeader(id)) return Stage::Skin;
            if (gMeshRepo.hasSkinInfo(id)) return Stage::FailedSkin;
        }
        for (S32 i = 0; i < mesh->getNumVolumeFaces(); ++i)
        {
            const auto& face = mesh->getVolumeFace(i);
            if (face.mNumVertices >= 3 && face.mNumIndices >= 3) return Stage::Usable;
        }
        return Stage::Placeholder;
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
            LL_INFOS("AttachmentDelivery") << "Interest clock started after self loaded region="
                                            << LLAttachmentTraffic::regionAlias(region) << LL_ENDL;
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
            LL_INFOS("AttachmentDelivery") << "Automatic interest reset trigger_alias=" << person.alias
                                            << " outfit_revision=" << person.revision << LL_ENDL;
            region->resetInterestList();
            return;
        }
    }

    Stage inspect(LLVOAvatar& av, const LLUUID& id, U8 point, const Object* seen,
                  U32& matched, U32& parts)
    {
        if (!point) return Stage::Provisional;
        LLViewerObject* obj = gObjectList.findObject(id);
        if (seen && seen->region == av.getRegion())
        {
            if (seen->routes & (1u << static_cast<U8>(Route::Filtered))) return Stage::Filtered;
            if (seen->waiting) return Stage::Waiting;
        }
        if (!obj || obj->isDead())
        {
            return seen && seen->region == av.getRegion() && seen->routes ?
                Stage::Received : Stage::Unobserved;
        }
        if (obj->getParent() != &av) return Stage::Parent;
        auto joint = av.mAttachmentPoints.find(point);
        if (joint == av.mAttachmentPoints.end() || !joint->second || !joint->second->isObjectAttached(obj))
        {
            for (const auto& entry : av.mAttachmentPoints)
                if (entry.second && entry.second->isObjectAttached(obj)) return Stage::Point;
            return Stage::Joint;
        }

        // Standard SL linksets expose the linked prims as children of the root.
        // No child count is assumed. A primitive-only linkset is legitimate.
        ++matched;
        Stage result = Stage::NoMesh;
        auto visit = [&](LLViewerObject* item)
        {
            if (!item || item->isDead()) return;
            ++parts;
            if (!item->isMesh()) return;
            const auto status = part(*item);
            if (result == Stage::NoMesh || status < result) result = status;
        };
        visit(obj);
        for (LLViewerObject* child : obj->getChildren()) visit(child);
        return result;
    }

    void spatial(std::ostream& out, LLVOAvatar& av, Wearer& person, const LLViewerCamera* camera,
                 bool due, const char* reason)
    {
        if (!person.loginVisit || !login.region || login.region != av.getRegion() ||
            login.region != gAgent.getRegion() || person.outfitRegion != login.region) return;

        // Join the outfit to the region history only when already emitting
        // a checkpoint. Preserve the earliest evidence across duplicate updates.
        if (person.firstPairMs == U32_MAX)
        {
            for (const auto& [id, point] : person.outfit.tasks)
            {
                if (!point || id.isNull()) continue;
                const auto* entry = history.locate(login.region, id);
                if (history.lost[std::hash<LLUUID>{}(id) % History::CAPACITY])
                    person.timingUncertain = true;
                if (entry->region == login.region && entry->id == id)
                    person.firstPairMs = std::min(person.firstPairMs, entry->firstPairMs);
            }
        }
        out << " sample_ms=" << startupMs(startup);
        if (person.firstPairMs != U32_MAX) out << " first_pair_ms=" << person.firstPairMs;
        if (person.timingUncertain) out << " timing_uncertain=1";
        const bool decloud = reason && std::string_view(reason) == "decloud";
        if (camera && (due || decloud || (measuring && !person.positioned)) &&
            login.sample(out, av, *camera)) person.positioned = true;
    }

    void observe(LLVOAvatar& av, Wearer& person, const char* reason)
    {
        const F64 now = LLFrameTimer::getElapsedSeconds();
        Counts counts{};
        Gaps gaps;
        bool haveGaps = false;
        // Spread the extra samples over the existing budgeted walker. Never
        // synchronously scan a whole crowd just because a boundary passed.
        const U32 sample = std::min(second, 90u) / 10u;
        const bool due = started && sample > person.lastSample;
        const bool audit = due || (reason && std::string_view(reason) != "appearance");
        U32 matched = 0, parts = 0;
        U32 gained = 0, lost = 0, childrenAdded = 0, childrenLost = 0;
        const bool current = profiling && person.outfitRegion && person.outfitRegion == av.getRegion();
        const U32 observedMs = current ? startupMs(startup) : U32_MAX;
        const bool needPair = current && person.pairMs == U32_MAX;
        const U32 rigMs = profiling ? LLAttachmentPresentation::firstRigMs(av) : U32_MAX;
        const bool firstDraw = rigMs != U32_MAX && person.firstRigMs == U32_MAX;
        if (firstDraw) person.firstRigMs = rigMs;
        U32 ordinary = 0, compressed = 0, cached = 0, otherParent = 0;
        counts[static_cast<size_t>(Stage::Provisional)] = static_cast<U32>(person.outfit.unnamed.size());
        for (const auto& [id, point] : person.outfit.tasks)
        {
            Root& root = person.roots[id];
            if (!root.alias) root.alias = ++aliases;
            const Object* seen = find(id);
            const U8 routes = seen && seen->region == av.getRegion() ? seen->routes : 0;
            ordinary += (routes & 1u) != 0;
            compressed += (routes & 2u) != 0;
            cached += (routes & 4u) != 0;
            if (routes && seen->parent && seen->parent != av.getLocalID()) ++otherParent;
            const U32 before = matched, priorParts = parts;
            const Stage stage = inspect(av, id, point, seen, matched, parts);
            if (current)
            {
                const bool associated = matched != before;
                const U32 children = associated ? parts - priorParts - 1 : 0;
                gained += associated && !root.associated;
                lost += !associated && root.associated;
                if (children > root.children) childrenAdded += children - root.children;
                else childrenLost += root.children - children;
                root.associated = associated;
                root.children = children;
                // A region alias may survive a teleport. Old or ambiguous
                // evidence cannot establish a fresh pair in this visit.
                if (needPair && point && routes)
                {
                    const auto* entry = history.locate(person.outfitRegion, id);
                    if (entry->region == person.outfitRegion && entry->id == id &&
                        entry->local == seen->local && !entry->changedLocal &&
                        !history.lost[std::hash<LLUUID>{}(id) % History::CAPACITY] &&
                        entry->firstPairMs >= person.registeredMs && entry->firstPairMs <= observedMs)
                        person.pairMs = std::min(person.pairMs, entry->firstPairMs);
                }
            }
            ++counts[static_cast<size_t>(stage)];
            if (audit && (stage == Stage::Unobserved || stage == Stage::Received || stage == Stage::Filtered))
            {
                gaps.add(history, av.getRegion(), id, person.announced);
                haveGaps = true;
            }
            if (root.stage != stage || root.routes != routes)
            {
                root.stage = stage;
                root.routes = routes;
                recent[transitions++ % MAX_TRANSITIONS] =
                    { person.alias, person.revision, root.alias, now - startTime, stage, routes };
            }
        }
        person.next = now + 2.0;
        if (current)
        {
            if (matched && person.firstMatchMs == U32_MAX) person.firstMatchMs = observedMs;
            if (parts > matched && person.firstChildMs == U32_MAX) person.firstChildMs = observedMs;
            if (matched && matched == static_cast<U32>(person.outfit.size()) && person.completeMs == U32_MAX)
                person.completeMs = observedMs;
        }
        if (!reason && !due && counts == person.counts && !firstDraw && !(needPair && person.pairMs != U32_MAX) &&
            !gained && !lost && !childrenAdded && !childrenLost) return;
        person.lastSample = sample;
        person.counts = counts;
        std::ostringstream line;
        line << "wearer=" << person.alias << " revision=" << person.revision
             << " event=" << (reason ? reason : "progress") << " entered=" << person.entered - startTime
             << " age=" << now - person.entered << " expected=" << person.outfit.size()
             << " attached=" << av.getAttachmentCount() << " ordinary=" << ordinary
             << " compressed=" << compressed << " cached=" << cached << " other_parent=" << otherParent;
        for (size_t i = 0; i < counts.size(); ++i)
            if (counts[i]) line << ' ' << names[i] << '=' << counts[i];
        if (haveGaps) gaps.print(line);
        if (started)
        {
            // Read the most recent viewer decision without re-running the
            // shape iterator, texture callbacks or mesh promotion logic.
            line << " second=" << second << " region=" << LLAttachmentTraffic::regionAlias(av.getRegion())
                 << " rez=" << av.mLastRezzedStatus << " loaded=" << static_cast<U32>(av.isFullyLoaded())
                 << " matched=" << matched << " parts=" << parts;
            const auto* camera = LLViewerCamera::getInstance();
            if (camera && av.mDrawable.notNull() && !av.isDead())
            {
                const auto relative = av.mDrawable->getWorldPosition() - camera->getOrigin();
                const auto distance = relative.length();
                if (std::isfinite(distance))
                {
                    // Coarse distance buckets (0-5, 5-10, 10-20, 20-40, 40-80, 80+ m).
                    const int band = (distance >= 5) + (distance >= 10) + (distance >= 20)
                                   + (distance >= 40) + (distance >= 80);
                    line << " range_band=" << band << " ahead="
                         << static_cast<U32>((relative * camera->getAtAxis()) >= 0);
                }
            }
            LLAttachmentPresentation::append(line, av);
            if (profiling)
            {
                line << " observed_ms=" << (current ? observedMs : startupMs(startup))
                     << " registered_ms=" << person.registeredMs;
                if (person.firstRigMs != U32_MAX) line << " first_rig_ms=" << person.firstRigMs;
                if (current)
                {
                    line << " gained=" << gained << " lost=" << lost
                         << " children_added=" << childrenAdded << " children_lost=" << childrenLost;
                    if (person.pairMs != U32_MAX) line << " visit_pair_ms=" << person.pairMs;
                    if (person.firstMatchMs != U32_MAX) line << " first_match_ms=" << person.firstMatchMs;
                    if (person.firstChildMs != U32_MAX) line << " first_child_ms=" << person.firstChildMs;
                    if (person.completeMs != U32_MAX) line << " complete_ms=" << person.completeMs;
                }
            }
            spatial(line, av, person, camera, due, reason);
        }
        LL_INFOS("AttachmentDelivery") << line.str() << LL_ENDL;
    }
};

std::unique_ptr<Session> session;

Wearer* lookup(LLVOAvatar& avatar)
{
    auto it = session->people.find(avatar.getID());
    return it != session->people.end() && it->second.instance == &avatar ? &it->second : nullptr;
}

bool cacheIdentity(LLVOCacheEntry& entry, LLUUID& id)
{
    // The shared data packer's cursor can be in use by deferred creation.
    // Decode the UUID and little-endian local ID from a private prefix.
    auto* data = entry.getDP();
    U8 prefix[sizeof(LLUUID::mData) + sizeof(U32)];
    if (!data || !data->getBuffer() || data->getBufferSize() < static_cast<S32>(sizeof(prefix)))
        return false;
    std::memcpy(prefix, data->getBuffer(), sizeof(prefix));
    LLDataPackerBinaryBuffer cursor(prefix, static_cast<S32>(sizeof(prefix)));
    U32 local = 0;
    return cursor.unpackUUID(id, "ID") && cursor.unpackU32(local, "LocalID") &&
           !id.isNull() && local && entry.getLocalID() == local;
}

bool needsDelivery(LLViewerRegion& region, const Object& obj, const LLUUID& wearer)
{
    const auto owner = session->people.find(wearer);
    if (owner == session->people.end()) return false;
    const auto& person = owner->second;
    if (person.outfitRegion != &region) return false;
    const auto task = person.outfit.tasks.find(obj.id);
    if (task == person.outfit.tasks.end() || !task->second) return false;
    auto* live = gObjectList.findObject(wearer);
    if (!live || live != person.instance || live->isDead() || live->getRegion() != &region ||
        live->getLocalID() != obj.acceptedParent || obj.parent != obj.acceptedParent ||
        obj.local == obj.acceptedParent) return false;
    auto* av = live->asAvatar();
    const auto point = av->mAttachmentPoints.find(task->second);
    if (point == av->mAttachmentPoints.end() || !point->second || point->second->getIsHUDAttachment())
        return false;

    auto* root = gObjectList.findObject(obj.id);
    if (root && (root->isDead() || root->getRegion() != &region || root->getLocalID() != obj.local ||
                 (root->getParent() && root->getParent() != av) ||
                 (root->getParent() == av && point->second->isObjectAttached(root)))) return false;
    auto* cache = region.getCacheEntry(obj.local);
    if (!root && (!cache || !cache->hasCurrentPair() || cache->getParentID() != obj.acceptedParent)) return false;
    LLUUID cached;
    if (cache && (!cacheIdentity(*cache, cached) || cached != obj.id ||
                  (cache->getParentID() && cache->getParentID() != obj.acceptedParent))) return false;

    return gObjectList.matchesAttachmentSlot(region, obj.acceptedParent, wearer, false, true) &&
           gObjectList.matchesAttachmentSlot(region, obj.local, obj.id, !root, false);
}

// Rediscover a current pairing without inventing a network receipt. Only
// the authoritative live parent or a confirmed cache parent supplies it.
Object* existingPair(LLViewerRegion& region, const LLUUID& id, LLVOCacheEntry* cache)
{
    if (session->find(id) || !session->wearersByTask.contains(id)) return nullptr;
    Object candidate;
    candidate.region = &region;
    candidate.id = id;
    if (cache)
    {
        candidate.local = cache->getLocalID();
        candidate.acceptedParent = cache->getParentID();
        candidate.packet = cache->getPairPacket();
    }
    else
    {
        auto* root = gObjectList.findObject(id);
        if (!root || root->isDead() || root->getRegion() != &region || !root->getParent()) return nullptr;
        auto* parent = static_cast<LLViewerObject*>(root->getParent());
        candidate.local = root->getLocalID();
        candidate.acceptedParent = parent->getLocalID();
    }
    if (!candidate.local || !candidate.acceptedParent) return nullptr;
    candidate.parent = candidate.acceptedParent;
    // A lookup can never displace a different current occupant.
    auto slots = session->slots.find(&region);
    if (slots != session->slots.end() && slots->second.contains(candidate.local)) return nullptr;
    auto [it, end] = session->wearersByTask.equal_range(id);
    for (; it != end; ++it)
    {
        if (!needsDelivery(region, candidate, it->second)) continue;
        auto& obj = session->track(&region, candidate.local, id);
        obj.parent = obj.acceptedParent = candidate.acceptedParent;
        obj.packet = candidate.packet;
        if (cache) ++session->cachedPairs;
        else ++session->livePairs;
        return &obj;
    }
    return nullptr;
}
}

void cachedPair(LLViewerRegion& region, LLVOCacheEntry& entry)
{
    LLUUID id;
    if (!session || !entry.hasCurrentPair() || !cacheIdentity(entry, id)) return;
    if (auto* obj = existingPair(region, id, &entry)) session->wake(*obj);
}

Requests takeRequests(LLViewerRegion& region)
{
    Requests out;
    if (!session || session->ready.empty() || !region.isAlive()) return out;
    auto pending = session->ready.find(&region);
    if (pending == session->ready.end()) return out;
    auto& search = pending->second;
    if (search.scanning && !region.visitAttachmentPairs(search.cursor))
    {
        search.cursor = 0;
        search.scanning = search.rescan;
        search.rescan = false;
    }
    auto& tasks = pending->second.tasks;
    // Bound a busy arrival without sampling the whole population. The
    // remaining task identities stay queued for the next ordinary flush.
    for (U32 checked = 0; checked < 64 && out.count < out.ids.size() && !tasks.empty(); ++checked)
    {
        const auto id = tasks.front();
        pending->second.cancel(id);
        auto* obj = session->find(id);
        if (!obj) obj = existingPair(region, id, nullptr);
        if (!obj || obj->region != &region || !obj->acceptedParent || obj->requested) continue;
        auto [it, end] = session->wearersByTask.equal_range(id);
        for (; it != end; ++it)
        {
            if (!needsDelivery(region, *obj, it->second)) continue;
            if (session->profiling)
            {
                session->selectedWaiting += obj->waiting;
                if (auto* live = gObjectList.findObject(id))
                {
                    ++session->selectedLive;
                    session->selectedNoParent += !live->getParent();
                    session->selectedNoDrawable += live->mDrawable.isNull();
                }
                else ++session->selectedCached;
            }
            out.ids[out.count++] = obj->local;
            ++session->addressed;
            break;
        }
    }
    if (tasks.empty() && !search.scanning) session->ready.erase(pending);
    return out;
}

void requested(LLViewerRegion* region, const U32* locals, U32 count)
{
    if (!on_main_thread() || !session) return;
    auto slots = session->slots.find(region);
    if (slots == session->slots.end()) return;
    for (U32 i = 0; i < count; ++i)
    {
        auto slot = slots->second.find(locals[i]);
        if (slot == slots->second.end()) continue;
        // A reliable packet owns retries even if the first socket send fails.
        if (auto* obj = session->find(slot->second); obj && obj->acceptedParent)
            obj->requested = true;
    }
}

void mapped(const LLUUID& id)
{
    if (!on_main_thread() || !session || session->wearersByTask.empty()) return;
    if (const auto* obj = session->find(id)) session->wake(*obj);
    else if (session->wearersByTask.contains(id))
    {
        auto* live = gObjectList.findObject(id);
        if (live && live->getRegion()) session->ready[live->getRegion()].push(id);
    }
    auto it = session->people.find(id);
    if (it != session->people.end() && it->second.outfitRegion)
    {
        for (const auto& [task, point] : it->second.outfit.tasks)
            if (point) session->locate(task, it->second.outfitRegion);
    }
}

void checkCacheSlot(LLViewerRegion* region, U32 local, U32 packet, const LLDataPackerBinaryBuffer* incoming)
{
    if (!on_main_thread() || !region) return;
    if (auto* entry = region->getCacheEntry(local))
    {
        LLUUID cached;
        if (!incoming || !incoming->getBuffer() ||
            incoming->getBufferSize() < static_cast<S32>(sizeof(cached.mData)) ||
            !cacheIdentity(*entry, cached) ||
            std::memcmp(incoming->getBuffer(), cached.mData, sizeof(cached.mData)) != 0)
            entry->invalidatePair(packet);
        else entry->confirmPair(packet);
    }
    if (!session) return;
    auto slots = session->slots.find(region);
    if (slots == session->slots.end()) return;
    auto occupant = slots->second.find(local);
    if (occupant == slots->second.end()) return;
    auto* obj = session->find(occupant->second);
    if (!obj || !obj->acceptedParent) return;
    const U32 behind = (obj->packet - packet) & 0x00ffffffu;
    if (behind && behind < 65536u) return;
    // A changed CRC does not identify the new occupant. Equal CRCs alone
    // are not enough either. Only a fresh accepted receipt can bind it.
    if (!incoming || !incoming->getBuffer() ||
        incoming->getBufferSize() < static_cast<S32>(sizeof(obj->id.mData)) ||
        std::memcmp(incoming->getBuffer(), obj->id.mData, sizeof(obj->id.mData)) != 0)
        obj->acceptedParent = 0;
}

void unkeyed(Unkeyed reason, U32 count)
{
    if (on_main_thread() && session)
        session->history.unattributed[static_cast<size_t>(reason)] += count;
}

void note(LLViewerRegion* region, U32 local, const LLUUID& id, Step step)
{
    if (!on_main_thread() || !session) return;
    if (!region || !local || id.isNull())
    {
        unkeyed(Unkeyed::Incomplete);
        return;
    }
    session->history.record(region, local, id, step, session->started ? &session->startup : nullptr);
}

void packed(LLViewerRegion* region, U32 local, const LLDataPackerBinaryBuffer* dp, Step step)
{
    // The full ID starts at offset zero. Reading it must not reset or advance
    // a shared data packer, even during a duplicate or failed admission.
    LLUUID id;
    if (!dp || !dp->getBuffer() || dp->getBufferSize() < static_cast<S32>(sizeof(id.mData) + sizeof(U32) + sizeof(U8)))
    {
        if (step == Step::CacheHit) LLAttachmentTraffic::cached(region, local, nullptr);
        unkeyed(Unkeyed::Incomplete);
        return;
    }
    std::memcpy(id.mData, dp->getBuffer(), sizeof(id.mData));
    if (step == Step::CacheHit) LLAttachmentTraffic::cached(region, local, &id);
    note(region, local, id, step);
    // CacheHit precedes ordering. Only the two post-acceptance paths can
    // make an existing entry addressable without a fresh object update.
    if ((step == Step::ActiveCache || step == Step::ValidCache) && on_main_thread() &&
        session && region && session->wearersByTask.contains(id))
    {
        auto* entry = region->getCacheEntry(local);
        auto* obj = session->find(id);
        if (entry && entry->getParentID() && (!obj || (obj->region == region && obj->local == local &&
            !(obj->routes & (1u << static_cast<U8>(Route::Filtered))))))
        {
            receipt(region, local, id, entry->getParentID(), gMessageSystem->getCurrentRecvPacketID(), Route::Cached);
        }
    }
}

void start()
{
    session = std::make_unique<Session>();
}

LLAttachmentTiming::Window* timingWindow()
{
    return session && session->profiling ? &session->timing : nullptr;
}

void beginStartup()
{
    if (!session || session->started || !gMessageSystem) return;
    session->started = session->measuring = session->profiling = true;
    session->startup = session->previousTick = Session::Clock::now();
    gMessageSystem->startAttachmentIntake();
    LLAttachmentTraffic::start();
    LLAttachmentPresentation::start(session->startup);
}

void cameraSent(LLViewerRegion* region, const LLVector3& origin, const LLVector3& direction)
{
    if (!session || !session->measuring || session->login.anchored || !region ||
        !LoginView::validDirection(direction)) return;
    const auto global = gAgent.getPosGlobalFromAgent(origin);
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(global.mdV[i])) return;
    auto& view = session->login;
    view.region = region;
    view.origin = global;
    view.anchored = true;
    std::ostringstream line;
    line << "login_camera_ms=" << startupMs(session->startup);
    LoginView::direction(line, direction);
    LL_INFOS("AttachmentDelivery") << line.str() << LL_ENDL;
}

void beginDisplay()
{
    if (session && session->profiling) session->displayStart = Session::Clock::now();
}

void endDisplay()
{
    if (!session || !session->profiling) return;
    const auto elapsed = Session::Clock::now() - session->displayStart;
    const U64 us = std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count();
    session->maxDisplayUs = std::max(session->maxDisplayUs, us);
    session->displayUs += us;
    session->timing.display.record(us);
    ++session->displays;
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
        session->unsubscribe(avatar.getID(), person.outfit);
        ++session->departed;
        person = Wearer{};
    }
    person.entered = LLFrameTimer::getElapsedSeconds();
    if (session->profiling) person.registeredMs = startupMs(session->startup);
    person.loginVisit = session->measuring;
    person.alias = ++session->entered;
    person.instance = &avatar;
    if (session->started) LLAttachmentPresentation::arrive(avatar);
    session->observe(avatar, person, "arrival");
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
        session->wakeOutfit(*person);
        return;
    }
    session->unsubscribe(avatar.getID(), person->outfit);
    person->outfitRegion = avatar.getRegion();
    ++person->revision;
    person->firstPairMs = U32_MAX;
    person->pairMs = person->firstMatchMs = person->firstChildMs = person->completeMs = U32_MAX;
    person->timingUncertain = false;
    person->announced = session->history.serial;
    person->outfit = std::move(outfit);
    for (const auto& [id, point] : person->outfit.tasks)
    {
        if (!point || id.isNull()) continue;
        session->wearersByTask.emplace(id, avatar.getID());
        if (auto* obj = session->find(id))
        {
            if (!obj->claimed)
            {
                session->claimed.splice(session->claimed.end(), session->objects, session->byID.at(id));
                obj->claimed = true;
            }
        }
        session->locate(id, person->outfitRegion);
    }
    person->roots.clear();
    session->observe(avatar, *person, "appearance");
}

void checkpoint(LLVOAvatar& avatar, const char* reason)
{
    if (!session) return;
    if (auto* person = lookup(avatar)) session->observe(avatar, *person, reason);
}

void depart(LLVOAvatar& avatar)
{
    if (!on_main_thread() || !session) return;
    auto* person = lookup(avatar);
    if (!person) return;
    checkpoint(avatar, "departure");
    session->unsubscribe(avatar.getID(), person->outfit);
    if (session->started) LLAttachmentPresentation::forget(avatar);
    session->people.erase(avatar.getID());
    ++session->departed;
}

void crossing(LLVOAvatar& avatar)
{
    if (!on_main_thread() || !session) return;
    if (auto* person = lookup(avatar))
    {
        person->loginVisit = false;
        if (session->profiling) person->registeredMs = startupMs(session->startup);
        if (!person->outfitRegion) return;
        // The same C++ avatar can visit the same region twice. Only an
        // accepted appearance in the new visit can authorize requests.
        session->unsubscribe(avatar.getID(), person->outfit);
        person->outfitRegion = nullptr;
    }
}

void retire(LLViewerRegion* region, U32 local, const LLUUID& id, Step reason)
{
    if (!on_main_thread() || !session || !region || !local) return;
    if (!id.isNull()) session->history.record(region, local, id, reason);
    auto reg = session->slots.find(region);
    if (reg == session->slots.end()) return;
    auto it = reg->second.find(local);
    if (it != reg->second.end() && (id.isNull() || it->second == id))
    {
        if (id.isNull()) session->history.record(region, local, it->second, reason);
        session->erase(it->second);
    }
}

void leaveRegion(LLViewerRegion* region)
{
    if (!on_main_thread() || !session || !region) return;
    if (session->interestRegion == region) session->interestRegion = nullptr;
    session->history.forget(region);
    if (session->login.region == region) session->login.region = nullptr;
    for (auto& [id, person] : session->people)
    {
        if (person.outfitRegion != region) continue;
        session->unsubscribe(id, person.outfit);
        person.outfitRegion = nullptr;
    }
    session->ready.erase(region);
    auto reg = session->slots.find(region);
    if (reg == session->slots.end()) return;
    auto retired = std::move(reg->second);
    session->slots.erase(reg);
    for (const auto& entry : retired) session->erase(entry.second);
}

void receipt(LLViewerRegion* region, U32 local, const LLUUID& id, U32 parent, U32 packet, Route route)
{
    if (!on_main_thread() || !session || !region || !local || id.isNull()) return;
    session->history.record(region, local, id, route == Route::Filtered ? Step::Blocked :
                            parent ? Step::Accepted : Step::Unparented);
    if (!parent && route != Route::Filtered && !session->find(id))
    {
        retire(region, local, LLUUID::null, Step::Replaced);
        return;
    }
    Object& obj = session->track(region, local, id);
    if (obj.acceptedParent != parent) obj.requested = false;
    obj.acceptedParent = route == Route::Filtered ? 0 : parent;
    if (obj.parent != parent) obj.waiting = false;
    obj.parent = parent;
    obj.packet = packet;
    if (route != Route::Filtered)
        obj.routes &= static_cast<U8>(~(1u << static_cast<U8>(Route::Filtered)));
    obj.routes |= static_cast<U8>(1u << static_cast<U8>(route));
    session->wake(obj);
}

void wait(LLViewerObject* child, U32 parent)
{
    if (!session || !child || !child->getRegion() || !child->getLocalID() || child->getID().isNull()) return;
    auto& obj = session->track(child->getRegion(), child->getLocalID(), child->getID());
    obj.parent = parent;
    obj.waiting = true;
    session->wake(obj);
}

void resolved(LLViewerObject* child, LLViewerObject* parent)
{
    if (!session || !child) return;
    auto* obj = session->find(child->getID());
    if (!obj || obj->region != child->getRegion() || obj->local != child->getLocalID()) return;
    obj->parent = parent ? parent->getLocalID() : 0;
    obj->waiting = false;
    session->wake(*obj);
}

void request(LLViewerObject& object, const LLUUID& asset, S32 lod)
{
    if (!on_main_thread() || !session || !object.getRegion() || !object.getLocalID() ||
        object.getID().isNull()) return;
    // setVolume may run before parenting. This is consumer demand and can
    // be satisfied by an existing job without starting another HTTP request.
    Object& obj = session->track(object.getRegion(), object.getLocalID(), object.getID());
    obj.asset = asset;
    obj.lod = lod;
}

void restartInterestClock()
{
    // A round trip or an off/on toggle can happen between frames.
    if (session) session->interestRegion = nullptr;
}

void tick(bool in_world)
{
    if (!session) return;
    const auto at = Session::Clock::now();
    if (in_world) session->checkInterest(at);
    if (session->started)
    {
        const U64 us = std::chrono::duration_cast<std::chrono::microseconds>(at - session->previousTick).count();
        session->previousTick = at;
        session->maxTickUs = std::max(session->maxTickUs, us);
        if (session->profiling) session->timing.loop.record(us);
        ++session->frames;
        session->report(at, false);
    }
    if (session->people.empty()) return;
    LL_PROFILE_ZONE_SCOPED;
    // A round-robin check covers late children, mesh and skin updates even
    // after decloud. Never walk the full crowd on a normal application tick.
    const F64 now = LLFrameTimer::getElapsedSeconds();
    const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(300);
    const auto count = std::min<size_t>(4, session->people.size());
    for (size_t i = 0; i < count; ++i)
    {
        auto it = session->people.upper_bound(session->cursor);
        if (it == session->people.end()) it = session->people.begin();
        session->cursor = it->first;
        auto& person = it->second;
        if (person.next > now) continue;
        LLViewerObject* obj = gObjectList.findObject(it->first);
        if (obj && !obj->isDead() && obj == person.instance)
            session->observe(*obj->asAvatar(), person, nullptr);
        if (std::chrono::steady_clock::now() >= until) break;
    }
}

void finish()
{
    if (!session) return;
    for (auto& [id, person] : session->people)
    {
        LLViewerObject* obj = gObjectList.findObject(id);
        if (obj && !obj->isDead() && obj == person.instance)
            session->observe(*obj->asAvatar(), person, "end");
    }
    session->report(Session::Clock::now(), true);
    // Export only short-lived aliases. A bounded tail plus aggregate checkpoints
    // keeps the log independent of the number of packets and rendered frames.
    const U64 end = session->transitions;
    const U64 begin = end > MAX_TRANSITIONS ? end - MAX_TRANSITIONS : 0;
    for (U64 i = begin; i < end; )
    {
        std::ostringstream line;
        for (size_t j = 0; j < 16 && i < end; ++j, ++i)
        {
            const auto& t = session->recent[i % MAX_TRANSITIONS];
            line << ' ' << t.time << '/' << t.wearer << '/' << t.revision << '/' << t.root
                 << '/' << names[static_cast<size_t>(t.stage)] << '/' << static_cast<U32>(t.routes);
        }
        LL_INFOS("AttachmentDelivery") << "transitions" << line.str() << LL_ENDL;
    }
    LL_INFOS("AttachmentDelivery") << "entered=" << session->entered << " departed=" << session->departed
        << " remaining=" << session->people.size() << " transitions=" << end
        << " addressed=" << session->addressed
        << " paired_live=" << session->livePairs << " paired_cache=" << session->cachedPairs
        << " overwritten=" << begin << " evictions=" << session->evictions << LL_ENDL;
    const auto& h = session->history;
    LL_INFOS("AttachmentDelivery") << "history_events=" << h.serial << " history_evictions=" << h.evictions
        << " unknown_region_blocks=" << h.unattributed[static_cast<size_t>(Unkeyed::UnknownRegion)]
        << " incomplete=" << h.unattributed[static_cast<size_t>(Unkeyed::Incomplete)]
        << " cache_misses=" << h.unattributed[static_cast<size_t>(Unkeyed::CacheMiss)]
        << " crc_misses=" << h.unattributed[static_cast<size_t>(Unkeyed::CrcMiss)] << LL_ENDL;
    session.reset();
}
}
