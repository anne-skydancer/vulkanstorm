// SPDX-License-Identifier: GPL-3.0-or-later
#include "llviewerprecompiledheaders.h"

#include "llattachmentdelivery.h"
#include "lldrawable.h"
#include "llframetimer.h"
#include "llmeshrepository.h"
#include "llthread.h"
#include "llviewerjointattachment.h"
#include "llviewerobjectlist.h"
#include "llvoavatar.h"
#include "llvovolume.h"

#include <algorithm>
#include <array>
#include <chrono>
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
    U32 alias = 0, revision = 0;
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
            erase(id);
        }
        auto reg = slots.find(region);
        if (reg != slots.end())
        {
            auto slot = reg->second.find(local);
            if (slot != reg->second.end()) erase(slot->second);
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

    Stage inspect(LLVOAvatar& av, const LLUUID& id, U8 point, const Object* seen)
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
        Stage result = Stage::NoMesh;
        auto visit = [&](LLViewerObject* item)
        {
            if (!item || item->isDead() || !item->isMesh()) return;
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
            const Stage stage = inspect(av, id, point, seen);
            ++counts[static_cast<size_t>(stage)];
            if (root.stage != stage || root.routes != routes)
            {
                root.stage = stage;
                root.routes = routes;
                recent[transitions++ % MAX_TRANSITIONS] =
                    { person.alias, person.revision, root.alias, now - startTime, stage, routes };
            }
        }
        person.next = now + 2.0;
        if (!reason && counts == person.counts) return;
        person.counts = counts;
        std::ostringstream line;
        line << "wearer=" << person.alias << " revision=" << person.revision
             << " event=" << (reason ? reason : "progress") << " entered=" << person.entered - startTime
             << " age=" << now - person.entered << " expected=" << person.outfit.size()
             << " attached=" << av.getAttachmentCount() << " ordinary=" << ordinary
             << " compressed=" << compressed << " cached=" << cached << " other_parent=" << otherParent;
        for (size_t i = 0; i < counts.size(); ++i)
            if (counts[i]) line << ' ' << names[i] << '=' << counts[i];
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
        ++session->departed;
        person = Wearer{};
    }
    person.entered = LLFrameTimer::getElapsedSeconds();
    person.alias = ++session->entered;
    person.instance = &avatar;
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
    session->people.erase(avatar.getID());
    ++session->departed;
}

void retire(LLViewerRegion* region, U32 local, const LLUUID& id)
{
    if (!on_main_thread() || !session) return;
    auto reg = session->slots.find(region);
    if (reg == session->slots.end()) return;
    auto it = reg->second.find(local);
    if (it != reg->second.end() && (id.isNull() || it->second == id))
        session->erase(it->second);
}

void leaveRegion(LLViewerRegion* region)
{
    if (!on_main_thread() || !session) return;
    auto reg = session->slots.find(region);
    if (reg == session->slots.end()) return;
    auto retired = std::move(reg->second);
    session->slots.erase(reg);
    for (const auto& entry : retired) session->erase(entry.second);
}

void receipt(LLViewerRegion* region, U32 local, const LLUUID& id, U32 parent, U32 packet, Route route)
{
    if (!on_main_thread() || !session || !region || !local || id.isNull()) return;
    if (!parent && route != Route::Filtered && !session->find(id))
    {
        retire(region, local, LLUUID::null);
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
    if (!session || session->people.empty()) return;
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
    session.reset();
}
}
