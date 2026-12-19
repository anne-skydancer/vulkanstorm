// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "lamp_pool.h"
#include <bit>

namespace render::lamps
{
// The pool schedules whole lamps. Physical D32F layers need only cover
// the union of faces used by each slot in this display. A slot reused
// later in the display still requires all earlier readers to be finished.
class Layers
{
    using Row=std::array<unsigned,6>;
    struct Slot { Mask faces{}; Row layers{}; };
    unsigned capacity;
    std::map<unsigned,Slot> resident;
public:
    explicit Layers(unsigned layers):capacity(layers)
    {
        if (!layers) throw std::invalid_argument("empty lamp layer bank");
    }

    // Reset alongside invalidation of the corresponding pool contents.
    // ShadowHistory must force new depth when an absent lamp returns.
    void reset() { resident.clear(); }

    std::vector<Row> assign(std::span<const Job> jobs)
    {
        std::map<unsigned,Slot> next;
        auto free=capacity;
        for (const auto& job:jobs)
        {
            const auto mask=job.group.request.faces;
            if (!mask || (mask&~63u)) throw std::invalid_argument("invalid lamp layer mask");
            auto& dst=next[job.slot];
            const auto count=unsigned(std::popcount(mask&~dst.faces));
            if (count>free) throw std::length_error("lamp depth layer budget exceeded");
            free-=count;
            dst.faces|=mask;
        }

        // Reserve survivors first, including high indices after a shrink.
        // Scratch space depends on live pairs, not the largest slot ID.
        std::vector<unsigned> occupied;
        occupied.reserve(capacity-free);
        for (auto& [id,dst]:next)
        {
            dst.layers.fill(UINT32_MAX);
            const auto old=resident.find(id);
            if (old==resident.end()) continue;
            for (auto m=dst.faces&old->second.faces;m;m&=m-1)
            {
                const auto i=std::countr_zero(m);
                dst.layers[i]=old->second.layers[i];
                occupied.push_back(dst.layers[i]);
            }
        }
        std::sort(occupied.begin(),occupied.end());
        auto used=occupied.begin();
        unsigned cursor=0;
        for (auto& entry:next)
        {
            auto& dst=entry.second;
            for (auto m=dst.faces;m;m&=m-1)
            {
                auto& layer=dst.layers[std::countr_zero(m)];
                if (layer!=UINT32_MAX) continue;
                while (used!=occupied.end() && *used==cursor) { ++used; ++cursor; }
                layer=cursor++;
            }
        }
        std::vector<Row> result;
        result.reserve(jobs.size());
        for (const auto& job:jobs)
        {
            auto& row=result.emplace_back(next.at(job.slot).layers);
            for (unsigned i=0;i<6;++i)
                if (!(job.group.request.faces&(1u<<i))) row[i]=UINT32_MAX;
        }
        resident.swap(next);
        return result;
    }
};
}
