// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
#pragma once

#include <cmath>

namespace LLGPURecommendation
{
// Hardware classes and quality levels are separate scales. Never feed an
// Ultra preset index back into the GPU class table (which ends at five).
struct Result
{
    int gpuClass;
    bool ultra;
};

constexpr int preset(Result result, bool safe)
{
    if (safe || result.gpuClass < 0) return 0;
    return result.gpuClass == 5 && result.ultra ? 6 : result.gpuClass;
}

inline bool validBandwidth(float gbps)
{
    return std::isfinite(gbps) && gbps > 0.f;
}

inline Result classify(float adjustedGbps, float class1, unsigned vramMiB,
                       bool modern, bool apple, bool lowMemory, bool noProbe)
{
    const bool measured = validBandwidth(adjustedGbps);
    const bool highCapacity = modern && !apple && vramMiB >= 12 * 1024;
    int tier = 0;
    if (noProbe || !measured)
    {
        // Preserve an explicit opt-out. On probe failure, use the driver's
        // capabilities conservatively. VRAM alone cannot establish throughput.
        if (apple) tier = 3;
        else if (!noProbe && modern)
        {
            if (highCapacity) tier = 4;
            else if (vramMiB >= 8 * 1024) tier = 3;
            else if (vramMiB >= 4 * 1024) tier = 2;
            else if (vramMiB >= 2 * 1024) tier = 1;
        }
    }
    else
    {
        if (!validBandwidth(class1)) class1 = 48.f;
        if (adjustedGbps <= class1) tier = 1;
        else if (adjustedGbps <= class1 * 2.f) tier = 2;
        else if (adjustedGbps <= class1 * 4.f || apple) tier = 3;
        else if (adjustedGbps <= class1 * 8.f) tier = 4;
        else tier = 5;
    }
    if (lowMemory && tier > 1) --tier;
    return {tier, tier == 5 && highCapacity && measured};
}
}
