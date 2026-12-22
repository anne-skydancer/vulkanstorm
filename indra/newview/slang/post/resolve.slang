// SPDX-License-Identifier: GPL-3.0-or-later
// Stochastic transparency in Vulkanstorm, copyright (C) 2026 Anne Skydancer.
// Temporal accumulation from Aurora Viewer PR 3663 (Gaalrauch / Rohacan Hirons).
#include "history.slang"
#ifdef ALPHA_MOTION
#include "surfaceHistory.slang"
#endif

[[vk::binding(10, 0)]] Sampler2D<float4> alpha_st_current;

struct Blend
{
    float4 color : SV_Target0;
    float4 extra : SV_Target1;
};

Blend resolved(float4 color, float total, float rejected)
{
    Blend value;
    value.color = color;
    value.extra = float4(total, rejected, 0, 0);
    return value;
}

float4 stoch_current(int2 pixel)
{
    return alpha_st_current.Load(int3(pixel, 0));
}

bool depthRange(float4 aux)
{
    return aux.a > 0 && aux.a <= aux.b && aux.b <= 1;
}

[shader("fragment")]
Blend alphaStochasticResolveF(float4 position : SV_Position)
{
    int2 pixel = int2(position.xy);
    int2 size = dimensions();
    if (alpha_st_mask.Load(int3(pixel, 0)) == 0) return resolved(0, 0, 1);
    float4 current = stoch_current(pixel);
    float4 aux = alpha_st_aux.Load(int3(pixel, 0));
    float total = aux.g;
    Blend fallback = resolved(current, total, 1);
    if (temporal.stoch_history_valid == 0 || current.a <= 0 || !depthRange(aux)) return fallback;
    float correction = current.a > 1e-5 ? total / current.a : 1.0;
    float weight = frameWeight(min(current.rgb * correction, 65504.0), min(aux.r * correction, 65504.0));
    if (weight >= 1.0) return fallback;
    float4 lo = current;
    float4 hi = current;
    float inverseFar = aux.a;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            int2 q = clamp(pixel + int2(x, y), 0, size - 1);
            float4 tap = stoch_current(q);
            if (validColor(tap))
            {
                lo = min(lo, tap);
                hi = max(hi, tap);
#ifndef ALPHA_MOTION
                float4 neighbour = alpha_st_aux.Load(int3(q, 0));
                if (tap.a > 0 && depthRange(neighbour)) inverseFar = min(inverseFar, neighbour.a);
#endif
            }
        }
    }
    lo.rgb -= aux.r;
    hi.rgb += aux.r;
    float2 uv;
    float spread;
#ifdef ALPHA_MOTION
    if (!surfaceReprojection(pixel, size, uv, spread)) return fallback;
#else
    if (!projectHistory(pixel, 1 - aux.b, size, uv)) return fallback;
    float2 farUV;
    spread = 1e6;
    if (projectHistory(pixel, 1 - inverseFar, size, farUV))
        spread = length((farUV - uv) * float2(size));
#endif
    float previous = previousOpacity(uv, size);
    float rejected = rejectHistory(previous, total, spread);
    if (!(previous >= 0 && previous <= 1) || rejected >= 1) return fallback;
    float4 old = cubicHistory(uv, size);
    float4 blended = lerp(clamp(old, lo, hi), current, lerp(weight, 1.0, rejected));
    if (!validColor(old) || !validColor(blended)) return fallback;
    return resolved(clamp(blended, 0, 65504.0), total, rejected);
}
