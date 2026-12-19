// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "resources.h"
#include "scene_lists.h"
#include <span>

// No GL/Vulkan handles, matrix handedness, texture lookups or viewer pointers.
// The producer supplies bounds in the same frame-relative coordinate space as
// the planes. A bound on a rig must include this pose or be marked unknown.
namespace render::world
{
using scene::Index;
using scene::Vec3;
using Plane=std::array<double,4>;
using Planes=std::array<Plane,6>;
using Snapshot=std::shared_ptr<const scene::Frame>;

struct Range
{
    Index first, count;
    bool operator==(const Range&) const = default;
};

// Once per immutable geometry revision, before upload. Remap local indices
// into the packed vertex stream here so every backend receives the same list.
// Do the complete validation before modifying a caller's output vector.
inline Range append(std::vector<Index>& packed, std::span<const Index> local,
                    std::int32_t base, Index vertexCount)
{
    const Index first=scene::index(packed.size()), count=scene::index(local.size());
    scene::require(count && !(count%3) && count<=INT32_MAX && first<scene::none-count);
    std::vector<Index> absoluteIndices;
    absoluteIndices.reserve(count);
    for (auto v:local)
    {
        const auto absolute=std::int64_t(v)+base;
        scene::require(absolute>=0 && absolute<vertexCount);
        absoluteIndices.push_back(Index(absolute));
    }
    packed.insert(packed.end(),absoluteIndices.begin(),absoluteIndices.end());
    return {first,count};
}

// A layout identifies all compatible immutable state, including pipeline,
// shader generation, material/pose table and sampler bindings. No implicit
// substitution for absent geometry, a pending mask or a stale actor.
struct Layout
{
    Handle vertices, indices, atlas;
    std::uint64_t state;
    bool operator==(const Layout&) const = default;
};
struct Binding
{
    scene::Key owner;
    Index face;
    Layout layout;
    Range range;
    Index indexCount;
};
struct Publication
{
    Snapshot frame;
    Receipt use;
    std::vector<std::optional<Binding>> bindings; // indexed by Frame::draws
};
using World=std::shared_ptr<const Publication>;
inline World freeze(Snapshot frame, Receipt use, std::vector<std::optional<Binding>> bindings)
{
    scene::require(frame && use.epoch && use.serial && frame->draws.size()==bindings.size());
    for (std::size_t i=0;i<bindings.size();++i)
    {
        if (!bindings[i]) continue;
        const auto& b=*bindings[i];
        const auto& d=frame->draws[i];
        const auto& o=frame->scene.objects.at(d.object);
        scene::require(b.owner==o.key && b.face==d.face && b.layout.state &&
                       b.range.count==o.surfaces.at(d.face).indices && b.range.count<=INT32_MAX &&
                       std::uint64_t(b.range.first)+b.range.count<=b.indexCount);
        for (auto h:{b.layout.vertices,b.layout.indices,b.layout.atlas})
            scene::require(h.id && h.epoch==use.epoch);
    }
    return std::make_shared<const Publication>(Publication{std::move(frame),use,std::move(bindings)});
}

struct Camera
{
    Index view;
    std::span<const Plane> clip; // all inside half-spaces are nonnegative
    Plane depth;                 // positive away from the viewer
    Plane water;
    bool below;
    // Explicit, per-view order for sorted alpha. Empty selects descending
    // centre depth. Equal depths keep the original snapshot order.
    std::span<const Index> alphaOrder{};
};
struct Span
{
    Layout layout;
    Index first, count;
};
struct Stream
{
    scene::List draws; // draw identity includes surface ordinal and pose index
    std::vector<Span> batches;
    void add(Index draw,const Layout& layout)
    {
        if (batches.empty() || batches.back().layout!=layout)
            batches.push_back({layout,scene::index(draws.size()),0});
        draws.push_back(draw);
        ++batches.back().count;
    }
};
struct Work
{
    World source;
    Index view;
    Stream solid, beforeWater, afterWater, transmission;
    scene::List pending;
    Index culled=0;
};

inline void validate(const Plane& p)
{
    scene::check(p);
    scene::require(p[0]!=0 || p[1]!=0 || p[2]!=0);
}
struct Extent { double low, high, center; };
inline Extent extent(const scene::Instance& o,const Plane& p)
{
    double lo=p[3],hi=p[3],scale=std::abs(p[3]);
    for (int k=0;k<3;++k)
    {
        const double a=p[k]*o.low[k], b=p[k]*o.high[k];
        lo+=std::min(a,b); hi+=std::max(a,b);
        scale+=std::max(std::abs(a),std::abs(b));
    }
    // Expand against float-rounding at clip and water boundaries.
    const double epsilon=8*std::numeric_limits<float>::epsilon()*scale;
    const Extent result{lo-epsilon,hi+epsilon,lo*.5+hi*.5};
    scene::require(scene::finite(result.low)&&scene::finite(result.high)&&scene::finite(result.center));
    return result;
}

inline Work compile(World source, const Camera& camera)
{
    scene::require(source && camera.view<source->frame->scene.views.size());
    const auto& f=*source->frame;
    const auto& v=f.scene.views[camera.view];
    scene::require(!v.hud);
    for (const auto& p:camera.clip) validate(p);
    validate(camera.depth);
    validate(camera.water);
    const auto& input=f.view(camera.view);
    Work out{std::move(source),camera.view,{},{},{},{},{},0};
    // A view normally has multiple surfaces per object. Test the bound once.
    std::vector<std::int8_t> visible(f.scene.objects.size(),-1);
    const auto ready=[&](Index id) {
        const auto object=f.draws[id].object;
        auto& admitted=visible[object];
        const auto& o=f.scene.objects[object];
        if (admitted<0)
        {
            admitted=1;
            if (!o.unknownBounds)
                for (const auto& p:camera.clip)
                    if (extent(o,p).high<0) { admitted=0; break; }
        }
        if (!admitted) { ++out.culled; return false; }
        if (!out.source->bindings[id]) { out.pending.push_back(id); return false; }
        return true;
    };
    for (auto id:input.visible)
        if (ready(id)) out.solid.add(id,out.source->bindings[id]->layout);
    struct Layer { Index id; double depth; bool before,after; };
    std::vector<Layer> layers;
    const bool ordered=!camera.alphaOrder.empty();
    scene::require(!ordered || (!v.shadow && camera.alphaOrder.size()==f.draws.size()));
    for (auto id:input.allAlpha)
    {
        if (!ready(id)) continue;
        if (v.shadow)
        {
            out.transmission.add(id,out.source->bindings[id]->layout);
            continue;
        }
        const auto& o=f.scene.objects[f.draws[id].object];
        const auto water=extent(o,camera.water);
        const bool bottom=o.unknownBounds || water.low<0;
        const bool top=o.unknownBounds || water.high>=0;
        const double z=ordered ? -double(camera.alphaOrder[id]) : extent(o,camera.depth).center;
        layers.push_back({id,z,camera.below?top:bottom,camera.below?bottom:top});
    }
    std::stable_sort(layers.begin(),layers.end(),[](auto a,auto b){return a.depth>b.depth;});
    for (auto layer:layers)
    {
        const auto& layout=out.source->bindings[layer.id]->layout;
        if (layer.before) out.beforeWater.add(layer.id,layout);
        if (layer.after) out.afterWater.add(layer.id,layout);
    }
    return out;
}
}
