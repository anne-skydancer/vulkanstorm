// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "record_source.h"
#include "../llspatialpartition.h"
#include "mesh_source.h"
#include <chrono>

namespace render_extract::records
{
// Owned values for a single display. Requested independently of resource
// admission. No pointer to a viewer object, journal slot or joint escapes.
struct CurrentMember
{
    Key key{};
    Placement where;
    std::array<float,6> agentBounds{};
    bool indexed{};
    std::size_t palette{};
};

inline bool outerBounds(LLDrawable& drawable,std::array<float,6>& bounds)
{
    auto* group=drawable.getSpatialGroup();
    if (!group || group->isDead()) return false;
    auto* partition=group->getSpatialPartition();
    if (!partition) return false;
    // Child extents are bridge local. Never interpret them as agent space.
    LLDrawable* source=&drawable;
    if (auto* bridge=partition->asBridge())
    {
        source=bridge;
        if (!source->getSpatialGroup() || source->getSpatialGroup()->isDead()) return false;
    }
    if (source->isDead() || !source->getEntry() || drawable.isNew()) return false;
    const auto* extents=source->getSpatialExtents();
    bool nonzero=false;
    for (int i=0;i<3;++i)
    {
        const float lo=extents[0].getF32ptr()[i], hi=extents[1].getF32ptr()[i];
        if (!meshFinite(lo) || !meshFinite(hi) || lo>hi) return false;
        bounds[i]=lo;
        bounds[3+i]=hi;
        nonzero|=lo!=hi;
    }
    return nonzero;
}

struct FrameUnit
{
    FrameGate gate;
    bool actorOwned{};
    std::vector<CurrentMember> members;
    std::vector<std::vector<Matrix>> transforms;
    explicit FrameUnit(Serial display,U32 tick):gate(display,tick) {}

    bool matches(const FrameUnit& next) const
    {
        if (actorOwned!=next.actorOwned || members.size()!=next.members.size() ||
            transforms!=next.transforms) return false;
        for (std::size_t i=0;i<members.size();++i)
        {
            const auto& a=members[i];
            const auto& b=next.members[i];
            if (a.key!=b.key || a.palette!=b.palette || a.indexed!=b.indexed ||
                a.agentBounds!=b.agentBounds || placementDifference(a.where,b.where).field) return false;
        }
        return true;
    }
};

struct FrameInputs
{
    using Clock=std::chrono::steady_clock;
    const Journal<Row>& journal;
    Serial display{};
    U32 tick{};
    int cursor{};
    std::map<Id,FrameUnit> units;
    Serial frames{}, requested{}, members{}, accepted{}, pending{}, changed{}, unavailable{},
           rigged{}, posed{}, actorUnits{}, unindexed{}, limits{}, unseen{}, ns{}, maxNs{};

    explicit FrameInputs(const Journal<Row>& source):journal(source) {}

    static LLViewerObject* owner(LLVOVolume& object)
    {
        // A seated avatar is separate from the seat. The regular wearer
        // owns all its attachments. Control avatars use their volume root.
        auto* root=object.getRootEdit();
        if (!root || root->isDead()) return nullptr;
        auto* parent=static_cast<LLViewerObject*>(root->getParent());
        return parent && parent->isAvatar() ? parent : root;
    }

    void collect(FrameUnit& unit,LLViewerObject& root,bool first)
    {
        // Only local temporaries borrow the live graph. Process the entire
        // unit or discard it, including overflow and missing attachments.
        std::vector<LLViewerObject*> queue{&root};
        std::map<std::pair<LLVOAvatar*,const LLMeshSkinInfo*>,std::size_t> palettes;
        for (std::size_t n=0;n<queue.size();++n)
        {
            auto* node=queue[n];
            if (!node || node->isDead() || gObjectList.findObject(node->getID())!=node)
            {
                unit.gate.require(false);
                return;
            }
            for (const auto& ptr:node->getChildren())
            {
                auto* child=ptr.get();
                if (child && child->isAvatar()) continue;
                if (queue.size()>=512 || !child || child->getParent()!=node)
                {
                    if (first) ++limits;
                    unit.gate.require(false);
                    return;
                }
                queue.push_back(child);
            }
            if (node==&root && node->isAvatar())
            {
                // A volume-only record cannot certify the base body yet.
                unit.actorOwned=true;
                continue;
            }
            auto* object=volume(node);
            if (!object || owner(*object)!=&root)
            {
                unit.gate.require(false);
                continue;
            }
            auto& out=unit.members.emplace_back();
            const auto id=look_detail::id(node->getID());
            out.key=journal.current(id).value_or(Key{id,0});
            out.where=placement(*object); // never from the deferred row
            const auto* row=journal.ready(out.key);
            if (first)
            {
                ++members;
                pending+=!row;
            }
            const auto* mesh=object->getVolume();
            auto* d=object->mDrawable.get();
            if (!out.where.drawable || !out.where.built || !mesh || d->getVObj().get()!=object)
            {
                unit.gate.require(false);
                continue;
            }
            out.indexed=outerBounds(*d,out.agentBounds);
            if (first) unindexed+=!out.indexed;
            // The visibility stamp was just incremented before the first
            // walk. Only the second walk can observe this display's stamp.
            else unseen+=d->getEntry() && !d->LLViewerOctreeEntryData::isVisible();
            const auto* skin=object->getSkinInfo();
            auto* actor=object->getAvatar();
            if (object->isAttachment() || actor)
            {
                unit.actorOwned=true;
                unit.gate.require(actor && !actor->isDead() && actor->isBuilt());
            }
            unit.gate.require(row && out.indexed && !out.where.orphan &&
                !out.where.hud && !out.where.forced && !out.where.hidden && !object->mGLTFAsset &&
                !object->isNoLOD() && !row->appearance->pending &&
                (!object->isMesh() || (mesh->isMeshAssetLoaded() && (skin || object->isSkinInfoUnavaliable()))) &&
                out.where.drawableFaces>0 && out.where.drawableFaces==mesh->getNumVolumeFaces() &&
                row->geometry->surfaces.size()==std::size_t(out.where.drawableFaces) &&
                row->appearance->looks.size()==std::size_t(out.where.drawableFaces));
            // An observed spatial AABB is never used to clip a posed caster.
            // Rigged records still need the body/pose bounds qualification.
            out.palette=unit.transforms.size();
            if (out.where.rigged)
            {
                if (first) ++rigged;
                bool ok=actor && !actor->isDead() && actor->isBuilt() && skin;
                if (ok)
                {
                    // Exact skin object within this walk includes bind shape,
                    // unlike mHash alone. Never key by a borrowed address across walks.
                    auto [it,inserted]=palettes.try_emplace(std::make_pair(actor,skin),out.palette);
                    out.palette=it->second;
                    if (inserted)
                    {
                        auto& pose=unit.transforms.emplace_back();
                        if (!mesh_source::skinTransforms(*actor,*skin,pose)) pose.clear();
                    }
                    ok=!unit.transforms[out.palette].empty();
                }
                if (first && ok) ++posed;
                unit.gate.require(ok && row && row->hasSkin && row->skinHash==skin->mHash &&
                    std::equal(row->bindShape.begin(),row->bindShape.end(),skin->mBindShapeMatrix.getF32ptr()));
                // Control avatars have no system body, but face coverage
                // and conservative animated bounds are still producer-owned.
                unit.actorOwned=true;
            }
            else
            {
                auto* parent=d->getParent();
                const bool valid=out.indexed && (!parent || !parent->isDead()) &&
                    !(skin && (object->isAttachment() || object->getControlAvatar()));
                unit.gate.require(valid && mesh_source::rigidTransform(*object,*d,unit.transforms.emplace_back()));
            }
        }
        unit.gate.require(!unit.members.empty());
    }

    void begin(Serial id)
    {
        units.clear();
        display=id;
        tick=gFrameCount;
        ++frames;
    }

    // Consumers ask for a complete unit before culling. Never filter this
    // request on camera visibility. Unrequested units stay with the producer.
    const FrameUnit* request(LLVOVolume& object)
    {
        auto* root=owner(object);
        if (!display || tick!=gFrameCount || !root || root->isDead()) return nullptr;
        const auto id=look_detail::id(root->getID());
        auto [it,inserted]=units.try_emplace(id,display,tick);
        auto& unit=it->second;
        if (inserted)
        {
            ++requested;
            collect(unit,*root,true);
        }
        const auto key=journal.current(look_detail::id(object.getID()));
        unit.gate.require(key && std::any_of(unit.members.begin(),unit.members.end(),
            [&](const CurrentMember& m){return m.key==*key;}));
        return &unit;
    }

    // Before resource admission can clear a dirty mark, check membership,
    // lifetime, parent transforms and every dependent member again. No
    // provisional result is permission to draw any portion of the unit.
    bool seal(FrameUnit& unit,Serial id)
    {
        if (!unit.gate.accepts(id,gFrameCount) || id!=display || unit.members.empty()) return false;
        auto* member=resolve(unit.members.front().key.id);
        auto* root=member ? owner(*member) : nullptr;
        FrameUnit next(id,gFrameCount);
        if (root) collect(next,*root,false);
        unit.gate.require(root && next.gate.accepts(id,gFrameCount) && unit.matches(next));
        return unit.gate.accepts(id,gFrameCount);
    }

    // Exercise the same demand reader on rotating whole units while M5
    // still draws through the producer. Stop between units, never mid-outfit.
    void beforeCull(Serial id)
    {
        const auto start=Clock::now();
        begin(id);
        const int size=gObjectList.getNumObjects();
        if (cursor>=size) cursor=0;
        for (int n=0;n<128 && cursor<size;++n)
        {
            if (auto* object=volume(gObjectList.getObject(cursor++))) request(*object);
            if (Clock::now()-start>=std::chrono::microseconds(500)) break;
        }
        elapsed(start);
    }

    void finish(Serial id)
    {
        const auto start=Clock::now();
        for (auto& pair:units)
        {
            auto& unit=pair.second;
            if (!unit.gate.accepts(id,gFrameCount)) ++unavailable;
            else if (!seal(unit,id)) ++changed;
            else if (unit.actorOwned) ++actorUnits;
            else ++accepted;
        }
        units.clear();
        display=0;
        elapsed(start);
    }

    void elapsed(Clock::time_point start)
    {
        const Serial cost=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count();
        ns+=cost;
        maxNs=std::max(maxNs,cost);
    }
};
}
