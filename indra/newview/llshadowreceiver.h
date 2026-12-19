// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llprojectorshadowpool.h"

// Extra detail for the faces that can illuminate the wearer's full bounds.
// This policy never selects casters, removes lights or changes their base LOD.
namespace llshadowreceiver
{
using llprojectorpool::Aabb;
using llprojectorpool::Pyramid;

inline bool reaches(const Aabb& receiver, const float center[3], float range,
                    const Pyramid& core, const Pyramid* beam)
{
    return llprojectorpool::pointBoxDistance(center, receiver) < range &&
           llprojectorpool::intersects(core, receiver) &&
           (!beam || llprojectorpool::intersects(*beam, receiver));
}

struct Request
{
    double until = 0;
    bool active = false;
    bool retained = false;
    uint32_t target = 0;

    void update(bool hit, double now)
    {
        active = hit;
        if (hit) until = now + 1.;
        retained = hit || now < until;
    }
};

// The ordinary level controller still owns the original requests. Reserve
// at most one quarter of the atlas for improvements and keep room for moves.
// Charge the entire requested square, even if its base is already larger.
inline uint32_t floorWidth(uint32_t side, size_t count, uint64_t baseArea)
{
    const uint64_t capacity = uint64_t(side) * side;
    if (!count || baseArea >= capacity) return 0;
    const uint64_t perFace = std::min(capacity / 4, capacity - baseArea) / count;
    for (uint32_t width = 512; width >= 128; width /= 2)
        if (perFace >= width * width) return width;
    return 0;
}

// At 65 faces on an 8192 atlas a uniform 512 floor no longer fits.
// Spread remaining space in stable lamp order, one whole lamp at a time,
// so the extra face does not resize every lamp at once.
template<class Records, class Paged>
uint32_t assign(Records& records, uint32_t side, int level, Paged paged)
{
    uint64_t baseArea = 0;
    size_t receivers = 0;
    for (const auto& entry : records)
    {
        const auto& rec = entry.second;
        if (paged(rec)) continue;
        const uint64_t n = llprojectorpool::levelSize(rec.base, level);
        baseArea += n*n;
        receivers += rec.receiver.retained;
    }
    const uint32_t floor = floorWidth(side, receivers, baseArea);
    const uint64_t capacity = uint64_t(side)*side;
    uint64_t spare = floor ? std::min(capacity/4, capacity-baseArea) - receivers*floor*floor : 0;
    for (auto it = records.begin(); it != records.end(); )
    {
        auto end = it;
        uint64_t count = 0;
        while (end != records.end() && end->second.lamp == it->second.lamp)
        {
            count += end->second.receiver.retained && !paged(end->second);
            ++end;
        }
        uint32_t target = floor;
        if (count && floor && floor < 512 && count*3*floor*floor <= spare)
        {
            spare -= count*3*floor*floor;
            target *= 2;
        }
        for (; it != end; ++it)
        {
            auto& demand = it->second.receiver;
            demand.target = demand.retained ? (paged(it->second) ? 512u : target) : 0;
        }
    }
    return floor;
}

template<class Records>
uint32_t assign(Records& records, uint32_t side, int level)
{
    return assign(records, side, level, [](const auto&) { return false; });
}

inline uint32_t width(uint32_t base, int level, const Request& request)
{
    const auto normal = llprojectorpool::levelSize(base, level);
    return std::max(normal, request.target);
}
}
