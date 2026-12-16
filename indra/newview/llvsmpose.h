// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer
//
// CPU layout for transient point-light shadow pages. No GL dependencies.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace vkstorm::vsmpose
{
constexpr uint32_t kAxis = 4;
constexpr uint32_t kMaxAxis = 8;
constexpr uint32_t kWidth = 64;
constexpr uint32_t kScratchRows = 16;
constexpr uint32_t kFaces = 6;
// Bound per-frame dynamic avatar pose submissions across local and remote casters.
constexpr uint32_t kMaxDraws = 72;

// Edge neighbours on the same axis x axis virtual face (axis in 1..8), without row wrap.
inline uint64_t adjacentPages(uint64_t mask, uint32_t axis = kAxis)
{
    if (axis == 0 || axis > kMaxAxis) return 0;
    const uint64_t valid = (axis == 8) ? ~uint64_t(0) : ((uint64_t(1) << (axis * axis)) - uint64_t(1));
    mask &= valid;
    uint64_t left_edge = 0;
    for (uint32_t r = 0; r < axis; ++r)
    {
        left_edge |= (uint64_t(1) << (r * axis));
    }
    const uint64_t right_edge = left_edge << (axis - 1);
    const uint64_t horizontal = ((mask & ~right_edge) << 1) | ((mask & ~left_edge) >> 1);
    const uint64_t vertical = (mask << axis) | (mask >> axis);
    return (horizontal | vertical) & valid & ~mask;
}

struct Light
{
    uint32_t slot = 0;
    float weight = 0.f;
    std::array<uint64_t, kFaces> masks{};
    uint32_t axis = kAxis;
    bool atomic = true;
};

struct Draw
{
    uint32_t slot = 0, face = 0;
    uint64_t mask = 0;
    uint32_t axis = kAxis;
    uint32_t x = 0, y = 0, width = 0, height = 0; // virtual rectangle within a cube face
    uint32_t offset = 0;                          // physical page offset within the temporary strip
};

using Rows = std::array<uint64_t, kScratchRows>;

inline bool place(Draw& draw, Rows& occupied)
{
    const uint32_t axis = (draw.axis >= 1 && draw.axis <= kMaxAxis) ? draw.axis : kAxis;
    uint32_t x1 = 0, y1 = 0;
    draw.x = draw.y = axis;
    for (uint32_t p = 0; p < axis * axis; ++p)
    {
        if (!(draw.mask & (uint64_t(1) << p))) continue;
        const uint32_t x = p % axis, y = p / axis;
        draw.x = std::min(draw.x, x);
        draw.y = std::min(draw.y, y);
        x1 = std::max(x1, x + 1);
        y1 = std::max(y1, y + 1);
    }
    if (!x1 || !y1) return false;
    draw.width = x1 - draw.x;
    draw.height = y1 - draw.y;
    for (uint32_t y = 0; y + draw.height <= kScratchRows; ++y)
    {
        uint64_t used = 0;
        for (uint32_t r = y; r < y + draw.height; ++r) used |= occupied[r];
        for (uint32_t x = 0; x + draw.width <= kWidth; ++x)
        {
            const uint64_t bits = (draw.width == 64 ? ~uint64_t(0) : ((uint64_t(1) << draw.width) - uint64_t(1))) << x;
            if (used & bits) continue;
            for (uint32_t r = y; r < y + draw.height; ++r) occupied[r] |= bits;
            draw.offset = y * kWidth + x;
            return true;
        }
    }
    return false;
}

// Commit atomic lights (local avatar) all-or-nothing so a silhouette never splits across a seam;
// allow non-atomic remote lights at the tail of the budget to place individual visible faces.
inline std::vector<Draw> layout(std::vector<Light>& lights)
{
    std::sort(lights.begin(), lights.end(), [](const Light& a, const Light& b) {
        if (a.weight != b.weight) return a.weight > b.weight;
        return a.slot < b.slot;
    });
    Rows occupied{};
    std::vector<Draw> draws;
    draws.reserve(kMaxDraws);
    for (const Light& light : lights)
    {
        if (draws.size() == kMaxDraws) break;
        if (light.atomic)
        {
            const auto start = draws.size();
            Rows trial = occupied;
            bool fits = true;
            for (uint32_t f = 0; f < kFaces; ++f)
            {
                if (!light.masks[f]) continue;
                Draw draw{light.slot, f, light.masks[f], light.axis, 0, 0, 0, 0, 0};
                if (draws.size() == kMaxDraws || !place(draw, trial))
                {
                    fits = false;
                    break;
                }
                draws.push_back(draw);
            }
            if (fits) occupied = trial;
            else draws.resize(start);
        }
        else
        {
            for (uint32_t f = 0; f < kFaces; ++f)
            {
                if (!light.masks[f] || draws.size() == kMaxDraws) continue;
                Draw draw{light.slot, f, light.masks[f], light.axis, 0, 0, 0, 0, 0};
                if (place(draw, occupied))
                {
                    draws.push_back(draw);
                }
            }
        }
    }
    return draws;
}
} // namespace vkstorm::vsmpose
