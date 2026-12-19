// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "alpha_visibility.h"
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

// Immutable same-view plan. Opaque bounds are optional, conservative
// certificates for ALL samples of a closed screen rectangle in [0,1]
// forward depth. An epoch must include view, pose, opaque depth and target.
namespace render::stochastic
{
using Word=std::uint32_t;
struct Bound
{
    std::uint64_t epoch{};
    float x0{}, y0{}, x1{}, y1{}, depth{};
    bool valid() const {
        return epoch && std::isfinite(x0) && std::isfinite(x1) &&
               std::isfinite(y0) && std::isfinite(y1) &&
               x0<x1 && y0<y1 && 0<=depth && depth<=1;
    }
};
struct Packet
{
    Word firstIndex{}, count{}, instance{}, rank{}, state{};
    std::int32_t baseVertex{};
    Bound nearest; // encloses raster and includes maximum pull across passes
    Visibility opacity{};
};

inline bool hidden(const Bound& nearest,const Bound& opaque,std::uint64_t epoch)
{
    return epoch && nearest.epoch==epoch && opaque.epoch==epoch &&
           nearest.valid() && opaque.valid() &&
           nearest.x0>=opaque.x0 && nearest.x1<=opaque.x1 &&
           nearest.y0>=opaque.y0 && nearest.y1<=opaque.y1 &&
           nearest.depth>opaque.depth;
}

struct Indexed
{
    Word count,instances,firstIndex;
    std::int32_t baseVertex;
    Word baseInstance;
};
static_assert(sizeof(Indexed)==20);

struct Run { Word first,count,rank,state; };

struct Plan
{
    std::vector<Indexed> commands;
    std::vector<Run> runs;
    void compile(std::span<const Packet> input,std::uint64_t epoch,const Bound& opaque={})
    {
        if (input.size()>std::size_t(std::numeric_limits<std::int32_t>::max()))
            throw std::length_error("stochastic command count");
        commands.clear();
        runs.clear();
        commands.reserve(input.size());
        for (const auto& p:input)
        {
            if (p.opacity.omit() || hidden(p.nearest,opaque,epoch)) continue;
            // Keep each primitive counter and stable identity local to its
            // original draw. Never sort floating-point blend operations.
            if (runs.empty() || runs.back().rank!=p.rank || runs.back().state!=p.state)
                runs.push_back({Word(commands.size()),0,p.rank,p.state});
            commands.push_back({p.count,1,p.firstIndex,p.baseVertex,p.instance});
            ++runs.back().count;
        }
    }
};
} // namespace render::stochastic
