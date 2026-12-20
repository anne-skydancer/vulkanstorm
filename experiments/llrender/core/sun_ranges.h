// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <climits>
#include <cstddef>
#include <functional>
#include <vector>

namespace render::sun
{
// Both ranges use absolute U16 index positions, never byte offsets.
// The draw identifies one live submission only for the duration of this call.
struct Span
{
    const void* draw;
    unsigned offset, count, first, size;
};

inline std::vector<std::size_t> planRanges(const std::vector<Span>& faces)
{
    constexpr std::size_t limit=64;
    if (faces.empty() || faces.size()>limit) return {};

    std::array<std::size_t,limit> order{};
    for (std::size_t i=0; i<faces.size(); ++i) order[i]=i;
    std::sort(order.begin(),order.begin()+faces.size(),[&](std::size_t i,std::size_t j)
    {
        const auto& a=faces[i];
        const auto& b=faces[j];
        return a.draw==b.draw ? a.first<b.first : std::less<const void*>{}(a.draw,b.draw);
    });

    std::array<bool,limit> accepted{};
    for (std::size_t begin=0, next=0; begin<faces.size(); begin=next)
    {
        const auto& draw=faces[order[begin]];
        next=begin+1;
        while (next<faces.size() && faces[order[next]].draw==draw.draw) ++next;
        if (!draw.draw || !draw.count || draw.count%3 || draw.count>UINT_MAX-draw.offset) continue;

        // A shared draw can leave the old path only if every index is covered once.
        unsigned cursor=draw.offset;
        const unsigned end=draw.offset+draw.count;
        std::size_t i=begin;
        for (; i<next; ++i)
        {
            const auto& face=faces[order[i]];
            if (face.offset!=draw.offset || face.count!=draw.count || face.first!=cursor ||
                !face.size || face.size%3 || face.size>end-cursor) break;
            cursor+=face.size;
        }
        if (i==next && cursor==end)
            for (i=begin; i<next; ++i) accepted[order[i]]=true;
    }

    std::vector<std::size_t> result;
    result.reserve(faces.size());
    for (std::size_t i=0; i<faces.size(); ++i)
        if (accepted[i]) result.push_back(i);
    return result;
}
}
