// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "world_submission.h"

namespace render::world
{
// A pose producer publishes separate geometry once, in compositeParts
// order. Bounds enclose this posed range in the same space as the lamps.
// A blank is explicit, for example an attachment hidden by its alpha map.
struct Part
{
    scene::Key owner;
    Range range;
    Vec3 low, high;
    bool unknown=false;
};
struct ProxyBuffer
{
    World source;
    lamps::Id pose;
    Handle vertices, indices;
    Index indexCount;
    std::vector<Part> parts;
};
struct ProxyRange { Index part; lamps::Mask faces; };
struct MovingJob
{
    light_work::Casters ordinary;
    Index buffer=scene::none;
    std::vector<ProxyRange> proxies;
};

// One job per unique moving producer, regardless of consumer count. Never
// substitute the beauty stream for a missing reduced range. Buffers belong
// to the same frozen submission and must outlive its completion receipt.
inline std::optional<std::vector<MovingJob>> compileMoving(
    const Family& family,std::span<const ProxyBuffer> buffers)
{
    const auto& plan=family.lights;
    scene::require(family.source && family.source->frame==plan.frame);
    const auto& objects=plan.frame->scene.objects;
    std::map<lamps::Id,Index> byPose;
    std::set<std::uint64_t> reduced;
    for (std::size_t i=0;i<buffers.size();++i)
    {
        const auto& b=buffers[i];
        scene::require(b.source==family.source && b.pose && byPose.emplace(b.pose,scene::index(i)).second);
        for (auto h:{b.vertices,b.indices})
        {
            scene::require(h.id && h.epoch==family.source->use.epoch);
            reduced.insert(h.id);
        }
        scene::require(b.vertices!=b.indices);
        if (b.parts.size()<plan.compositeParts.size()) return {};
        scene::require(b.parts.size()==plan.compositeParts.size());
        Index end=0;
        for (std::size_t j=0;j<b.parts.size();++j)
        {
            const auto& part=b.parts[j];
            scene::require(objects.at(plan.compositeParts[j]).key==part.owner);
            const auto r=part.range;
            if (!r.count) { scene::require(!r.first); continue; }
            scene::require(r.first>=end && !(r.count%3) && r.count<=INT32_MAX &&
                           std::uint64_t(r.first)+r.count<=b.indexCount);
            end=r.first+r.count;
            scene::check(part.low); scene::check(part.high);
            for (int k=0;k<3;++k) scene::require(part.low[k]<=part.high[k]);
        }
    }
    if (!reduced.empty())
        for (const auto& b:family.source->bindings) if (b)
            scene::require(!reduced.contains(b->layout.vertices.id) && !reduced.contains(b->layout.indices.id));
    std::vector<MovingJob> result;
    result.reserve(plan.moving.size());
    scene::Instance bound;
    for (Index i=0;i<plan.moving.size();++i)
    {
        auto& job=result.emplace_back();
        job.ordinary=plan.movingWorldCasters(i);
        if (plan.compositeParts.empty()) continue;
        const auto& moving=plan.moving[i];
        const auto found=byPose.find(moving.pose);
        if (found==byPose.end()) return {};
        job.buffer=found->second;
        const auto& parts=buffers[job.buffer].parts;
        const auto& light=plan.fixed.at(moving.fixed);
        for (Index j=0;j<parts.size();++j)
        {
            const auto owner=plan.compositeParts[j];
            const auto& part=parts[j];
            if (!part.range.count || owner==light.light ||
                std::binary_search(light.excluded.begin(),light.excluded.end(),owner)) continue;
            bound.low=part.low; bound.high=part.high; bound.unknownBounds=part.unknown;
            const auto mask=light.guarded.overlap(bound,light.demand.moving);
            if (mask) job.proxies.push_back({j,mask});
        }
    }
    return result;
}
}
