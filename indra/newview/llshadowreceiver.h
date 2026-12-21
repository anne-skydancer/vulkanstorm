// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llprojectorshadowpool.h"

// Extra static detail for planar spot maps. Point pages have their own
// fixed resolution. The light list and the set of casters never change.
namespace llshadowreceiver
{
using llprojectorpool::Aabb;
using llprojectorpool::Pyramid;

inline bool reaches(const Aabb& receiver, const float center[3], float range,
                    const Pyramid& beam)
{
    return llprojectorpool::pointBoxDistance(center, receiver) < range &&
           llprojectorpool::intersects(beam, receiver);
}

enum class Priority { Inactive, Crowd, Wearer };

struct Request
{
    double until = 0;
    Priority priority = Priority::Inactive;
    uint32_t target = 0;

    void update(bool wearer, bool crowd, double now)
    {
        if (wearer) until = now + 1.;
        priority = wearer || now < until ? Priority::Wearer :
                   (crowd ? Priority::Crowd : Priority::Inactive);
    }
};

inline uint32_t width(uint32_t base, int level, const Request& request)
{
    return std::max(llprojectorpool::levelSize(base, level), request.target);
}

// A lamp is one contiguous run. Its cells use one texel pitch, including
// their 16-texel guard strips. Charge each requested square in full, even
// when the normal level already supplies part of it. This bounds the uplift
// by both the spare atlas area and one quarter of the atlas.
template<class Records>
void assign(Records& records, uint32_t side, int level)
{
    uint64_t baseArea = 0;
    for (auto& entry : records)
    {
        auto& rec = entry.second;
        rec.receiver.target = 0;
        const uint64_t n = llprojectorpool::levelSize(rec.base, level);
        baseArea += n*n;
    }
    const uint64_t capacity = uint64_t(side)*side;
    if (baseArea >= capacity) return;
    uint64_t spare = std::min(capacity/4, capacity-baseArea);
    for (const auto priority : {Priority::Wearer, Priority::Crowd})
    {
        size_t count = 0;
        for (const auto& entry : records)
        {
            const auto& rec = entry.second;
            if (rec.receiver.priority == priority && llprojectorpool::levelSize(rec.base,level) < 512)
                ++count;
        }
        if (!count) continue;
        uint32_t floor = 512;
        while (floor >= 128 && spare / count < floor*floor) floor /= 2;
        if (floor < 128) continue;
        const uint64_t square = floor*floor;
        spare -= count*square;
        for (auto it = records.begin(); it != records.end(); )
        {
            auto end = it;
            const auto& first = it->second;
            while (end != records.end() && end->second.lamp == first.lamp) ++end;
            if (first.receiver.priority == priority && llprojectorpool::levelSize(first.base,level) < 512)
            {
                uint32_t target = floor;
                const uint64_t extra = 3*square*first.grid.count();
                if (floor < 512 && extra <= spare)
                {
                    spare -= extra;
                    target *= 2;
                }
                for (; it != end; ++it) it->second.receiver.target = target;
            }
            else it = end;
        }
    }
}
}
