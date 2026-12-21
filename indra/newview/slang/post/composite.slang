// SPDX-License-Identifier: GPL-3.0-or-later
// Stochastic transparency in Vulkanstorm, copyright (C) 2026 Anne Skydancer.
// Grain smoothing from Aurora Viewer PR 3663 (Gaalrauch / Rohacan Hirons).
#include "opacity.slang"
#include "history.slang"

float4 stoch_current(int2 pixel)
{
    return alpha_st_history.Load(int3(pixel, 0));
}

float4 corrected(int2 pixel, out float correction)
{
    float4 raw = stoch_current(pixel);
    float total = alpha_st_aux.Load(int3(pixel, 0)).g;
    correction = raw.a > 1e-5 ? total / raw.a : 1.0;
    return float4(max(min(raw.rgb * correction, halfMax), 0), total);
}

float3 smoothHistory(int2 pixel)
{
    float correction;
    float4 center = corrected(pixel, correction);
    float noise = min(alpha_st_aux.Load(int3(pixel, 0)).r * correction, halfMax);
    float weight = frameWeight(center.rgb, noise);
    if (weight >= 1.0 || center.a <= 0.0) return center.rgb;
    float rejected = alpha_st_extra.Load(int3(pixel, 0)).g;
    float reach = st_grain_reach(noise, weight, rejected);
    int2 last = dimensions() - 1;
    float3 mid = center.rgb;
    for (int radius = 1; radius <= 2; ++radius)
    {
        float4 sum = float4(mid, 1) * 0.01;
        for (int y = -radius; y <= radius; ++y)
        {
            for (int x = -radius; x <= radius; ++x)
            {
                float unused;
                float4 tap = corrected(clamp(pixel + int2(x, y), 0, last), unused);
                float3 d = abs(tap.rgb - mid);
                float distance = max(d.r, max(d.g, d.b)) / reach;
                float similarity = st_like_total(tap.a, center.a);
                sum += float4(tap.rgb, 1.0) * similarity * exp(-distance * distance);
            }
        }
        mid = sum.rgb / sum.a;
    }
    return mid;
}

[shader("fragment")]
float4 alphaStochasticCompositeF(float4 position : SV_Position) : SV_Target
{
    int2 pixel = int2(position.xy);
    if (samples.st_temporal != 0 && alpha_st_mask.Load(int3(pixel, 0)) == 0) discard;
    float2 tg = 0;
    float4 sum = 0;
    for (int lane = 0; lane < samples.st_samples_hw; ++lane)
    {
        tg += transmissionSample(pixel, lane);
        if (samples.st_temporal == 0 || samples.st_glow != 0)
            sum += contribution(accumulation.Load(pixel, lane));
    }
    float total = opacitySum(tg.x);
    float count = float(max(samples.st_samples, 1));
    sum /= count;
    float correction = sum.a > 1e-5 ? total / sum.a : 1.0;
    if (samples.st_glow != 0)
    {
        float glow = min(tg.y / count * correction, halfMax);
        if (glow <= 0) discard;
        return float4(0, 0, 0, glow);
    }
    if (total <= 0) discard;
    float3 color;
    if (samples.st_temporal != 0)
    {
        // Preserve the history buffer's half-precision rounding.
        float3 v = smoothHistory(pixel);
        float3 h = float3(f16tof32(f32tof16(v.x)), f16tof32(f32tof16(v.y)), f16tof32(f32tof16(v.z)));
        color = (nanBits(h.r) || nanBits(h.g) || nanBits(h.b)) ? float3(0) : min(max(h, 0), halfMax);
    }
    else color = min(sum.rgb * correction, halfMax);
    return float4(color, total);
}
