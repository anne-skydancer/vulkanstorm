// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "scene_lists.h"
#include "lamp_plan.h"

namespace render::light_work
{
using scene::Index;
using lamps::Id;
using lamps::Mask;
using Vector=std::array<double,3>;
inline void require(bool ok)
{
    if (!ok) throw std::invalid_argument("invalid local light work");
}

// Coordinates relative to the publication anchor. The basis is supplied
// by the projection owner, including a projector's virtual apex. Forward
// points into the beam. The point convention is +X,+Y,-Z for these axes.
struct Projection
{
    Vector apex{}, right{1,0,0}, up{0,1,0}, forward{0,0,-1};
    double nearDepth=.05, farDepth=0, tanX=1, tanY=1;
    // Cover precision differences between the generated planes and the
    // rasterizer. The producer includes its transform error in this bound.
    double margin=0;
    bool operator==(const Projection&) const = default;
};
// A rejected live projection needs a reason without changing the strict
// layout or the valid face masks used by the rest of the renderer.
enum class ProjectionIssue { valid, apex, axes, scalars, depth, slope, margin, length, orthogonality };
struct Layout
{
    ProjectionIssue issue;
    Mask faces{};
};
inline Layout inspectLayout(bool projector,const Projection& p) noexcept
{
    using Issue=ProjectionIssue;
    for (double x:p.apex) if (!scene::finite(x)) return {Issue::apex};
    const Vector axes[]={p.right,p.up,p.forward};
    for (const auto& a:axes) for (double x:a) if (!scene::finite(x)) return {Issue::axes};
    for (double x:{p.nearDepth,p.farDepth,p.tanX,p.tanY,p.margin})
        if (!scene::finite(x)) return {Issue::scalars};
    if (!(p.nearDepth>0 && p.farDepth>p.nearDepth)) return {Issue::depth};
    if (!(p.tanX>0 && p.tanY>0)) return {Issue::slope};
    if (!(p.margin>=0)) return {Issue::margin};
    for (unsigned i=0;i<3;++i)
        for (unsigned j=0;j<=i;++j)
        {
            double dot=0;
            for (int k=0;k<3;++k) dot+=axes[i][k]*axes[j][k];
            if (!(std::abs(dot-(i==j?1.:0.))<1.e-5))
                return {i==j ? Issue::length : Issue::orthogonality};
        }
    if (!projector) return {Issue::valid,63};
    if (std::max(p.tanX,p.tanY)<=1.05) return {Issue::valid,1};
    return {Issue::valid,1u|(p.tanX>1 ? 6u : 0u)|(p.tanY>1 ? 24u : 0u)};
}
inline Mask layout(bool projector,const Projection& p)
{
    const auto checked=inspectLayout(projector,p);
    scene::require(checked.issue!=ProjectionIssue::apex && checked.issue!=ProjectionIssue::axes);
    require(checked.issue==ProjectionIssue::valid);
    return checked.faces;
}

struct Guarded
{
    static constexpr unsigned interior=512, guard=16;
    static constexpr double tangent=1.+2.*guard/interior;
    struct Plane { Vector n; double offset; };
    using Frustum=std::array<Plane,6>;
    std::array<Frustum,6> planes{};
    Vector apex;
    double margin;
    Mask present;
    Guarded(const Projection& p,Mask faces):apex(p.apex),margin(p.margin),present(faces)
    {
        require(faces==layout(faces!=63,p));
        const auto neg=[](Vector a) { for (auto& x:a) x=-x; return a; };
        const Vector axes[]={p.right,p.up,p.forward};
        // Face ordering is front, right, left, up, down, back. For culling
        // only, the two transverse axes of a square may be interchanged.
        constexpr unsigned axis[]={2,0,0,1,1,2};
        for (unsigned i=0;i<6;++i) if (faces&(1u<<i))
        {
            const auto z=axis[i];
            const auto f=i==2 || i==4 || i==5 ? neg(axes[z]) : axes[z];
            auto& out=planes[i];
            out[0]={f,-p.nearDepth};
            out[1]={neg(f),p.farDepth};
            for (unsigned j=0;j<4;++j)
            {
                // Both cube faces and rectangular projectors rasterize the
                // 16-texel guard on each side of the nominal aperture.
                const double t=tangent*(faces==1 ? (j<2 ? p.tanX : p.tanY) : 1.);
                const auto& side=axes[(z+1+j/2)%3];
                for (int k=0;k<3;++k)
                    out[2+j].n[k]=t*f[k]+(j%2 ? -side[k] : side[k]);
                scene::check(out[2+j].n);
            }
        }
    }

    Mask overlap(const scene::Instance& o,Mask candidates) const
    {
        require(!(candidates&~present));
        if (o.unknownBounds || o.incomplete || o.missingPose || o.impostor) return candidates;
        Vector lo,hi;
        for (int k=0;k<3;++k)
        {
            lo[k]=double(o.low[k])-apex[k]-margin;
            hi[k]=double(o.high[k])-apex[k]+margin;
        }
        Mask mask=candidates;
        for (auto bits=candidates;bits;bits&=bits-1)
        {
            const auto face=std::countr_zero(bits);
            for (const auto& p:planes[face])
            {
                double support=p.offset,scale=std::abs(p.offset);
                for (int k=0;k<3;++k)
                {
                    const double v=p.n[k]*(p.n[k]<0 ? lo[k] : hi[k]);
                    support+=v;
                    scale+=std::abs(v);
                }
                if (support < -32*std::numeric_limits<double>::epsilon()*(1+scale))
                {
                    mask&=~(1u<<face);
                    break;
                }
            }
        }
        return mask;
    }
};

struct Shadow
{
    // A policy is an isolated visibility and storage namespace, with
    // its own lamps::Cache. Revisions must cover geometry and alpha data.
    Id policy, pose;
    Projection projection;
    std::array<lamps::Stamp,6> stamps{};
    // Authoritative shadow exclusions, independent of the eye's draw list.
    scene::List excluded;
};
struct Request { Index light; std::optional<Shadow> shadow; };
struct View { Index id,sceneView; std::vector<Request> ordered; };
struct Binding
{
    Index light, fixed=scene::none, moving=scene::none;
};
struct Submission { Index id,sceneView; std::vector<Binding> ordered; };
struct Caster { Index draw; Mask faces; };
using Casters=std::vector<Caster>;
struct Fixed
{
    Index light;
    Id policy;
    lamps::Demand demand;
    Projection projection;
    Guarded guarded;
    scene::List excluded;
};
struct Moving { Index fixed; Id pose; };
struct Plan
{
    std::shared_ptr<const scene::Frame> frame;
    std::vector<Submission> views;
    std::vector<Fixed> fixed;
    std::vector<Moving> moving;
    scene::List ordinary;       // draw indices, no avatar or attachment surfaces
    scene::List compositeParts; // object indices, one per reduced component
    std::map<Id,std::vector<lamps::Demand>> demands;
    std::map<std::pair<Id,Index>,Index> producers;

    // Invoke once per cache group with the mask actually needing work.
    // A clean fixed hit performs no caster walk. Scene admission groups
    // contiguous surfaces by object, even across different draw pools.
private:
    Casters select(Index producer,Mask faces,bool dynamic) const
    {
        const auto& p=fixed.at(producer);
        require(!(faces&~p.demand.faces));
        Casters result;
        if (!faces) return result;
        Index last=scene::none;
        Mask included=0;
        for (auto draw:dynamic ? ordinary : frame->fixed)
        {
            const auto index=frame->draws[draw].object;
            if (index!=last)
            {
                last=index;
                included=index==p.light || std::binary_search(p.excluded.begin(),p.excluded.end(),index)
                    ? 0 : p.guarded.overlap(frame->scene.objects[index],faces);
            }
            if (included) result.push_back({draw,included});
        }
        return result;
    }
public:
    // Cache::begin returns lamp-key order, which can differ from either
    // eye's submission order. A cache ordinal is never a producer index.
    Index producer(Id policy,const lamps::Group& group) const
    {
        const auto& d=group.request;
        const auto object=frame->bySlot.find(scene::index(d.key.lamp));
        require(object!=frame->bySlot.end());
        const auto i=producers.find({policy,object->second});
        require(i!=producers.end());
        const auto& expected=fixed.at(i->second).demand;
        require(expected.key==d.key && expected.faces==d.faces && expected.stamps==d.stamps &&
                expected.moving==d.moving && !(group.redraw&~d.faces));
        return i->second;
    }
    Casters fixedCasters(Id policy,const lamps::Group& group) const
    {
        return select(producer(policy,group),group.redraw,false);
    }
    Casters movingWorldCasters(Index id) const
    {
        const auto i=moving.at(id).fixed;
        return select(i,fixed.at(i).demand.moving,true);
    }
};

// The caller supplies the actual submitted lights, including auxiliary
// views. Never rank them again or infer eligibility from a previous view.
// Scene::unresolved is deliberately retained for the publication owner.
inline Plan compile(std::shared_ptr<const scene::Frame> frame,std::span<const View> inputs)
{
    require(bool(frame));
    Plan result;
    result.frame=frame;
    std::set<Index> ids;
    std::map<std::pair<Index,Id>,Index> moving;
    for (const auto& input:inputs)
    {
        require(input.id && ids.insert(input.id).second && input.sceneView<frame->viewLists.size());
        const auto& allowed=frame->view(input.sceneView).eligibleLights;
        auto& view=result.views.emplace_back(Submission{input.id,input.sceneView,{}});
        std::set<Index> seen;
        for (const auto& request:input.ordered)
        {
            const auto i=request.light;
            require(std::binary_search(allowed.begin(),allowed.end(),i) && seen.insert(i).second);
            auto& binding=view.ordered.emplace_back(Binding{i});
            if (!request.shadow) continue;
            const auto& s=*request.shadow;
            const auto& o=frame->scene.objects[i];
            require(s.policy && s.pose);
            const auto [it,first]=result.producers.try_emplace({s.policy,i},scene::index(result.fixed.size()));
            binding.fixed=it->second;
            if (first)
            {
                const Mask faces=layout(o.lamp->projector,s.projection);
                for (unsigned j=0;j<6;++j) if (faces&(1u<<j))
                {
                    const auto& a=s.stamps[j];
                    require(a.projection && a.projection==s.stamps[0].projection && a.allocation && a.opaque);
                }
                Index prior=scene::none;
                for (auto x:s.excluded)
                {
                    require(x<frame->scene.objects.size() && (prior==scene::none || x>prior));
                    prior=x;
                }
                lamps::Demand demand{{o.key.slot,o.key.generation},faces,faces,s.stamps};
                result.fixed.push_back({i,s.policy,demand,s.projection,Guarded(s.projection,faces),s.excluded});
                result.demands[s.policy].push_back(demand);
            }
            else
            {
                const auto& p=result.fixed[binding.fixed];
                require(p.projection==s.projection && p.demand.stamps==s.stamps && p.excluded==s.excluded);
            }
            auto [pose,unique]=moving.try_emplace({binding.fixed,s.pose},scene::index(result.moving.size()));
            binding.moving=pose->second;
            if (unique) result.moving.push_back({binding.fixed,s.pose});
        }
    }
    // Partition once, before any lamp traversal. A composite never becomes
    // a list of detailed draw indices, even if its pose is unavailable.
    if (!result.moving.empty()) for (auto draw:frame->moving)
    {
        const auto i=frame->draws[draw].object;
        const auto& o=frame->scene.objects[i];
        if (!(o.avatar || o.attached || o.rigged || o.skeleton.slot)) result.ordinary.push_back(draw);
        else if (result.compositeParts.empty() || result.compositeParts.back()!=i)
            result.compositeParts.push_back(i);
    }
    return result;
}
}
