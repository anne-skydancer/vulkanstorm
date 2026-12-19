// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "world_submission.h"

namespace render::world
{
// One history per stream of complete families, owned alongside its policy
// caches. Feed every prepared family through update before Cache::begin.
// Only Cache::finish grants reuse. A failed draw can still force a full
// retry even when the next family's inputs are unchanged.
class ShadowHistory
{
    using Id=lamps::Id;
    using Mask=lamps::Mask;
    using Key=lamps::Key;
    struct Light
    {
        light_work::Projection projection;
        lamps::Demand input;
        std::vector<Key> excluded;
        std::array<Id,6> token{};
    };
    struct State
    {
        // Retain one immutable CPU publication, no resource ownership.
        // Handle + range must identify immutable geometry while cached.
        World source;
        std::vector<Range> runs; // per object, offsets into Frame::fixed
        std::vector<texture::Request> images; // in that same fixed order
        std::map<std::pair<Id,Key>,Light> lights;

        const scene::Instance* caster(Key key) const
        {
            const auto& f=*source->frame;
            const auto i=f.bySlot.find(Index(key.lamp));
            if (i==f.bySlot.end() || !runs[i->second].count) return nullptr;
            const auto& o=f.scene.objects[i->second];
            return o.key.generation==key.generation ? &o : nullptr;
        }
    };
    State last;
    Id sequence=0;

    static Key identity(const scene::Instance& o) { return {o.key.slot,o.key.generation}; }
    static bool sameDraw(const State& a,Index i,const State& b,Index j)
    {
        const auto x=a.source->frame->fixed[i],y=b.source->frame->fixed[j];
        const auto& left=*a.source->bindings[x];
        const auto& right=*b.source->bindings[y];
        const auto coverage=a.source->frame->draws[x].coverage;
        if (coverage!=b.source->frame->draws[y].coverage ||
            left.face!=right.face || left.layout.vertices!=right.layout.vertices ||
            left.layout.indices!=right.layout.indices || left.range!=right.range ||
            left.indexCount!=right.indexCount || left.layout.state!=right.layout.state) return false;
        // A pending refinement is invisible to the frozen family. Compare
        // the pinned recipient, revision, mip range, color space and image.
        if (coverage==scene::Coverage::mask || coverage==scene::Coverage::blend)
            return left.layout.atlas==right.layout.atlas && a.images[i]==b.images[j];
        return true;
    }
    static bool same(const State& a,Index i,const State& b,Index j)
    {
        const auto& x=a.source->frame->scene.objects[i];
        const auto& y=b.source->frame->scene.objects[j];
        const auto p=a.runs[i],q=b.runs[j];
        if (p.count!=q.count || x.key!=y.key || x.type!=y.type || x.lod!=y.lod ||
            x.low!=y.low || x.high!=y.high || x.transform!=y.transform ||
            x.impostor!=y.impostor || x.unknownBounds!=y.unknownBounds ||
            x.incomplete!=y.incomplete || x.missingPose!=y.missingPose ||
            x.enabled!=y.enabled || x.hidden!=y.hidden || x.hud!=y.hud ||
            x.casts!=y.casts || x.surfaces!=y.surfaces) return false;
        for (Index n=0;n<p.count;++n)
            if (!sameDraw(a,p.first+n,b,q.first+n)) return false;
        return true;
    }

    // Fixed -> moving removes the former footprint immediately. Moving
    // -> fixed adds the actual settled footprint. No proxy pose revision
    // or beauty-view admission is a fixed-layer dependency.
    static std::vector<const scene::Instance*> changes(const State& a,const State& b)
    {
        std::vector<const scene::Instance*> result;
        const auto& old=*a.source->frame;
        const auto& now=*b.source->frame;
        std::vector<bool> matched(a.runs.size());
        Index highest=0;
        for (Index j=0;j<b.runs.size();++j)
        {
            if (!b.runs[j].count) continue;
            const auto& y=now.scene.objects[j];
            const auto it=old.bySlot.find(y.key.slot);
            if (it!=old.bySlot.end() && a.runs[it->second].count)
            {
                const Index i=it->second;
                matched[i]=true;
                // Preserve relative blend order without treating a simple
                // shift of dense indices after a removal as a scene edit.
                const bool reordered=i<highest;
                highest=std::max(highest,i);
                if (!reordered && same(a,i,b,j)) continue;
                const auto& x=old.scene.objects[i];
                // Material or texture changes usually have one common
                // footprint. Avoid repeating that test for every lamp.
                if (x.key!=y.key || x.low!=y.low || x.high!=y.high ||
                    x.unknownBounds!=y.unknownBounds || x.impostor!=y.impostor ||
                    x.missingPose!=y.missingPose || x.incomplete!=y.incomplete)
                    result.push_back(&x);
            }
            result.push_back(&y);
        }
        for (Index i=0;i<a.runs.size();++i)
            if (a.runs[i].count && !matched[i]) result.push_back(&old.scene.objects[i]);
        return result;
    }

public:
    struct Stats
    {
        std::size_t changedBounds=0, overlapTests=0, revisedFaces=0;
    };
    ShadowHistory()=default;
    ShadowHistory(const ShadowHistory&)=delete;
    ShadowHistory& operator=(const ShadowHistory&)=delete;
    // Never rewind face identities while a cache could retain old pages.
    void reset() { last={}; }

    Stats update(Family& family)
    {
        auto& plan=family.lights;
        const auto& source=family.source;
        scene::require(source && source->frame && source->frame==plan.frame &&
                       source!=last.source && source->bindings.size()==family.textures.size());
        const auto& f=*source->frame;
        const auto& sceneData=f.scene;
        State now;
        now.source=source;
        now.runs.resize(sceneData.objects.size());
        now.images.reserve(f.fixed.size());
        for (Index draw:f.fixed)
        {
            const auto& binding=source->bindings.at(draw);
            const auto& image=family.textures[draw];
            scene::require(binding && image && binding->layout.atlas==image->image);
            auto& run=now.runs.at(f.draws[draw].object);
            if (!run.count) run.first=scene::index(now.images.size());
            scene::require(run.first+run.count==now.images.size());
            ++run.count;
            now.images.push_back(image->request);
        }
        const bool cold=!last.source || source->use.epoch!=last.source->use.epoch ||
            sceneData.origin!=last.source->frame->scene.origin ||
            (source->frame!=last.source->frame &&
             (f.reset || Id(sceneData.tick)!=Id(last.source->frame->scene.tick)+1));
        const auto delta=cold ? std::vector<const scene::Instance*>{} : changes(last,now);
        Stats stats{delta.size()};
        Id cursor=sequence;
        struct Patch { lamps::Demand *request,*producer; const Light* light; };
        std::vector<Patch> patches;
        patches.reserve(plan.fixed.size());
        for (auto& [policy,demands]:plan.demands)
        for (auto& d:demands)
        {
            auto& p=plan.fixed.at(plan.producer(policy,{d,0}));
            const auto key=std::pair{policy,d.key};
            const auto [it,added]=now.lights.try_emplace(key,Light{p.projection,d,{}});
            scene::require(added);
            auto& light=it->second;
            for (auto i:p.excluded) light.excluded.push_back(identity(sceneData.objects.at(i)));
            std::sort(light.excluded.begin(),light.excluded.end());
            const auto prior=last.lights.find(key);
            Mask dirty=d.faces;
            // Forget absent lights. A returning lamp must incorporate all
            // edits made while there was no projection to receive damage.
            if (!cold && prior!=last.lights.end() && prior->second.projection==p.projection &&
                prior->second.input.faces==d.faces)
            {
                const auto& old=prior->second;
                light.token=old.token;
                dirty=0;
                for (unsigned j=0;j<6;++j)
                    if ((d.faces&(1u<<j)) && old.input.stamps[j]!=d.stamps[j]) dirty|=1u<<j;
                const auto touch=[&](const scene::Instance* o) {
                    if (!o || dirty==d.faces || identity(*o)==d.key) return;
                    ++stats.overlapTests;
                    dirty|=p.guarded.overlap(*o,d.faces&~dirty);
                };
                const auto excluded=[](const Light& l,Key k) {
                    return std::binary_search(l.excluded.begin(),l.excluded.end(),k);
                };
                // An exclusion is keyed by object generation, never a
                // transient dense index. Damage the side that used to draw
                // the object or the side that now admits it.
                if (old.excluded!=light.excluded)
                {
                    for (auto k:old.excluded) if (!excluded(light,k)) touch(now.caster(k));
                    for (auto k:light.excluded) if (!excluded(old,k)) touch(last.caster(k));
                }
                for (auto o:delta)
                {
                    if (dirty==d.faces) break;
                    if (!excluded(old,identity(*o)) || !excluded(light,identity(*o))) touch(o);
                }
            }
            for (unsigned j=0;j<6;++j) if (dirty&(1u<<j))
            {
                if (cursor==UINT64_MAX) throw std::overflow_error("shadow history exhausted");
                light.token[j]=++cursor;
                ++stats.revisedFaces;
            }
            patches.push_back({&d,&p.demand,&light});
        }
        scene::require(patches.size()==plan.fixed.size());
        // Commit both copies only after all validation and allocation.
        // The private input above still contains the original opaque stamp.
        for (const auto& patch:patches)
            for (unsigned j=0;j<6;++j) if (patch.request->faces&(1u<<j))
                patch.request->stamps[j].opaque=patch.producer->stamps[j].opaque=patch.light->token[j];
        sequence=cursor;
        last=std::move(now);
        return stats;
    }
};
}
