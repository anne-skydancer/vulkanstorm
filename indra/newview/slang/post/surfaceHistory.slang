// SPDX-License-Identifier: GPL-3.0-or-later
// Stochastic transparency in Vulkanstorm, copyright (C) 2026 Anne Skydancer.
// The opacity pass owns all writes. The resolve sees four read-only R32UI images.
[[vk::binding(1, 0)]] RWTexture2D<uint> motionX;
[[vk::binding(2, 0)]] RWTexture2D<uint> motionY;
[[vk::binding(3, 0)]] RWTexture2D<uint> motionIdentity;
[[vk::binding(4, 0)]] RWTexture2D<uint> priorIdentity;
[[vk::binding(11, 0)]] Sampler2D<float> depthMap;
[[vk::binding(12, 0)]] Sampler2D<float> sceneDepth;

uint2 motionBounds(int2 pixel)
{
    return uint2(motionX[pixel], motionY[pixel]);
}

// Each previous identity must be supported by this frame on the same
// depth plane. Intersections reject mixed surfaces even when the owner
// happens to match.
bool supportsTap(int2 base, int2 axes, int2 size, uint prior, float depth, float2 lo, float2 hi)
{
    uint either = 0u;
    uint both = 0xffffffffu;
    for (int j = 0; j <= axes.y; ++j)
    {
        for (int i = 0; i <= axes.x; ++i)
        {
            int2 p = clamp(base + int2(i, j), 0, size - 1);
            uint key = motionIdentity[p];
            if ((key >> 20) != (prior >> 20) || depthMap.Load(int3(p, 0)) != depth) return false;
            either |= key;
            both &= key;
            uint2 q = motionBounds(p);
            lo = min(lo, float2(q & 65535u) - 32768.0);
            hi = max(hi, 32768.0 - float2(q >> 16));
            if (any(q == 0xffffffffu) || length(hi - lo) > 16.0) return false;
        }
    }
    return (prior & either) == prior && (either != both || prior == both);
}

bool surfaceReprojection(int2 pixel, int2 size, out float2 previous, out float spread)
{
    previous = 0;
    spread = 0;
    if (temporal.motionHistory == 0) return false;
    uint key = motionIdentity[pixel];
    uint2 q = motionBounds(pixel);
    if (key == 0u || key == 0xffffffffu || any(q == 0u) || any(q == 0xffffffffu)) return false;
    float2 lo = float2(q & 65535u) - 32768.0;
    float2 hi = 32768.0 - float2(q >> 16);
    if (any(hi < lo) || length(hi - lo) > 16.0) return false;
    spread = length(hi - lo) / 1024.0;
    previous = (float2(pixel) + 0.5 + (lo + hi) / 2048.0) / float2(size);
    if (any(previous < 0) || any(previous >= 1)) return false;
    float depth = depthMap.Load(int3(pixel, 0));
    if (sceneDepth.Load(int3(pixel, 0)) != depth) return false;
    // Cover exactly the nonzero taps of the Catmull-Rom footprint.
    float2 location = previous * float2(size);
    int2 center = int2(location);
    float2 offset = location - (float2(center) + 0.5);
    int2 axes = int2(abs(offset) >= (1.0 / 64));
    int2 base = center - axes * (1 + int2(offset < 0));
    uint support = 0u;
    for (int j = 0; j <= 3 * axes.y; ++j)
    {
        for (int i = 0; i <= 3 * axes.x; ++i)
        {
            int2 tap = clamp(base + int2(i, j), 0, size - 1);
            uint prior = priorIdentity[tap];
            if ((prior >> 20) != (key >> 20) || sceneDepth.Load(int3(tap, 0)) != depth) return false;
            if (prior != key && !supportsTap(pixel - 2 * axes + int2(i, j), axes, size, prior, depth, lo, hi))
                return false;
            support |= prior;
        }
    }
    return (support & key) == key;
}
