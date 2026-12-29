// SPDX-License-Identifier: GPL-3.0-or-later
#include "llviewerprecompiledheaders.h"

#include "llattachmentdelivery.h"
#include "llattachmentpresentation.h"
#include "llattachmenttraffic.h"
#include "lldatapacker.h"
#include "lldrawable.h"
#include "llframetimer.h"
#include "llmeshrepository.h"
#include "llthread.h"
#include "llviewercamera.h"
#include "llviewerjointattachment.h"
#include "llviewerobjectlist.h"
#include "llvoavatar.h"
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
struct Evidence
{
    LLViewerRegion* region = nullptr;
    LLUUID id;
    U64 first = 0, last = 0;
    U32 local = 0, mask = 0;
    Step latest = Step::Full;
    bool changedLocal = false;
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

    void record(LLViewerRegion* region, U32 local, const LLUUID& id, Step step)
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
};

struct Root
{
    U32 alias = 0;
    Stage stage = Stage::Count;
    U8 routes = 0;
};

struct Wearer
{
    const LLVOAvatar* instance = nullptr; // compare only, resolve live objects through gObjectList
    U32 alias = 0, revision = 0, lastSample = 0;
    U64 announced = 0;
    F64 entered = 0, next = 0;
    Outfit outfit;
    std::map<LLUUID, Root> roots;
    Counts counts{};
};

struct Transition
{
    U32 wearer, revision, root;
    F64 time;
    Stage stage;
    U8 routes;
};

struct Session
{
    // LLFrameTimer is advanced by the viewer, so measure stalls with a
    // monotonic clock that also advances during display and socket waits.
    using Clock = std::chrono::steady_clock;
    Clock::time_point startup{}, previousTick{}, displayStart{};
    bool started = false, measuring = false;
    U32 second = 0, frames = 0, displays = 0;
    U64 maxTickUs = 0, maxDisplayUs = 0, displayUs = 0;

    void report(Clock::time_point now, bool finish)
    {
        if (!started) return;
        using namespace std::chrono;
        const auto elapsed = static_cast<U32>(duration_cast<seconds>(now - startup).count());
        if (!finish && elapsed < second + (measuring ? 1u : 10u)) return;
        second = elapsed;
        if (gMessageSystem) gMessageSystem->reportAttachmentIntake(second, finish);
        LLAttachmentTraffic::report(second, finish);
        LL_INFOS("AttachmentDelivery") << "window second=" << second
            << " elapsed_ms=" << duration_cast<milliseconds>(now - startup).count()
            << " finish=" << static_cast<U32>(finish) << " ticks=" << frames
            << " max_tick_us=" << maxTickUs << " displays=" << displays
            << " display_us=" << displayUs << " max_display_us=" << maxDisplayUs << LL_ENDL;
        frames = displays = 0;
        maxTickUs = maxDisplayUs = displayUs = 0;
        if (measuring && (finish || second >= 90))
        {
            LLAttachmentPresentation::stop();
            measuring = false;
        }
    }

    History history;
    std::list<Object> objects;
    std::unordered_map<LLUUID, std::list<Object>::iterator> byID;
    std::unordered_map<LLViewerRegion*, std::unordered_map<U32, LLUUID>> slots;
    std::map<LLUUID, Wearer> people;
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

    void erase(const LLUUID& id)
    {
        auto it = byID.find(id);
        if (it == byID.end()) return;
        const auto obj = it->second;
        auto region = slots.find(obj->region);
        if (region != slots.end())
        {
            region->second.erase(obj->local);
            if (region->second.empty()) slots.erase(region);
        }
        objects.erase(obj);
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
        if (objects.size() == MAX_RECEIPTS)
        {
            erase(objects.front().id);
            ++evictions;
        }
        Object& obj = objects.emplace_back();
        obj.id = id;
        obj.region = region;
        obj.local = local;
        byID.emplace(id, std::prev(objects.end()));
        slots[region][local] = id;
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
            const Stage stage = inspect(av, id, point, seen, matched, parts);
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
        if (!reason && !due && counts == person.counts) return;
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
    session->history.record(region, local, id, step);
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
}

void start()
{
    session = std::make_unique<Session>();
}

void beginStartup()
{
    if (!session || session->started || !gMessageSystem) return;
    session->started = session->measuring = true;
    session->startup = session->previousTick = Session::Clock::now();
    gMessageSystem->startAttachmentIntake();
    LLAttachmentTraffic::start();
    LLAttachmentPresentation::start();
}

void beginDisplay()
{
    if (session && session->measuring) session->displayStart = Session::Clock::now();
}

void endDisplay()
{
    if (!session || !session->measuring) return;
    const auto elapsed = Session::Clock::now() - session->displayStart;
    const U64 us = std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count();
    session->maxDisplayUs = std::max(session->maxDisplayUs, us);
    session->displayUs += us;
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
        ++session->departed;
        person = Wearer{};
    }
    person.entered = LLFrameTimer::getElapsedSeconds();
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
    if (person->revision && person->outfit == outfit) return;
    ++person->revision;
    person->announced = session->history.serial;
    person->outfit = std::move(outfit);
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
    if (!on_main_thread() || !session || !lookup(avatar)) return;
    checkpoint(avatar, "departure");
    if (session->started) LLAttachmentPresentation::forget(avatar);
    session->people.erase(avatar.getID());
    ++session->departed;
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
    session->history.forget(region);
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
    if (obj.parent != parent) obj.waiting = false;
    obj.parent = parent;
    obj.packet = packet;
    if (route != Route::Filtered)
        obj.routes &= static_cast<U8>(~(1u << static_cast<U8>(Route::Filtered)));
    obj.routes |= static_cast<U8>(1u << static_cast<U8>(route));
}

void wait(LLViewerObject* child, U32 parent)
{
    if (!session || !child || !child->getRegion() || !child->getLocalID() || child->getID().isNull()) return;
    auto& obj = session->track(child->getRegion(), child->getLocalID(), child->getID());
    obj.parent = parent;
    obj.waiting = true;
}

void resolved(LLViewerObject* child, LLViewerObject* parent)
{
    if (!session || !child) return;
    auto* obj = session->find(child->getID());
    if (!obj || obj->region != child->getRegion() || obj->local != child->getLocalID()) return;
    obj->parent = parent ? parent->getLocalID() : 0;
    obj->waiting = false;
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

void tick()
{
    if (!session) return;
    if (session->started)
    {
        const auto at = Session::Clock::now();
        const U64 us = std::chrono::duration_cast<std::chrono::microseconds>(at - session->previousTick).count();
        session->previousTick = at;
        session->maxTickUs = std::max(session->maxTickUs, us);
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
