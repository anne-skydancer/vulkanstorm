// SPDX-License-Identifier: GPL-3.0-or-later
// Stochastic transparency in Vulkanstorm, copyright (C) 2026 Anne Skydancer.
// Grain estimation from Aurora Viewer PR 3663 (Gaalrauch / Rohacan Hirons).
// Share the lane sanitisation and targets with the eight-lane fast path.
#include "alphaMeasure.slang"

struct Samples
{
    int st_samples_hw;
    int st_samples;
    int st_temporal;
    int st_glow;
};
[[vk::binding(4, 0)]] ConstantBuffer<Samples> samples;

[shader("vertex")]
float4 postDeferredNoTCV(float3 position : POSITION, out float2 vary_fragcoord : TEXCOORD0) : SV_Position
{
    vary_fragcoord = position.xy * 0.5 + 0.5;
    return float4(position, 1);
}

// Reject first differences that straddle a silhouette. Select the smoother
// side independently on each axis, keeping the negative side on ties.
float depthStep(int2 pixel, int2 axis, int2 last, float center)
{
    float best = 1e30;
    float slope = 0;
    for (int side = -1; side <= 1; side += 2)
    {
        int2 farTap = pixel + 2 * side * axis;
        if (any(farTap < 0) || any(farTap > last)) continue;
        float inner = opaqueDepth.Load(int3(pixel + side * axis, 0));
        float outer = opaqueDepth.Load(int3(farTap, 0));
        float a = (inner - center) * float(side);
        float b = (outer - inner) * float(side);
        float bend = abs(b - a);
        if (bend <= 0.25 * abs(a) + 4.0 / 16777216.0 && bend < best)
        {
            best = bend;
            slope = a;
        }
    }
    return slope;
}

// samplePosition is the fragment's hardware sample position, bound to
// gl_SamplePosition by the display interface adapter.
[shader("fragment")]
float alphaStochasticExpandF(float4 position : SV_Position, float2 samplePosition : TEXCOORD0) : SV_Depth
{
    int2 pixel = int2(position.xy);
    float depth = opaqueDepth.Load(int3(pixel, 0));
    if (depth >= 1.0) return 1.0;
    uint w, h;
    opaqueDepth.GetDimensions(w, h);
    int2 last = int2(w, h) - 1;
    float2 slope = float2(depthStep(pixel, int2(1, 0), last, depth),
                          depthStep(pixel, int2(0, 1), last, depth));
    return saturate(depth + dot(samplePosition - 0.5, slope));
}

float2 transmissionSample(int2 pixel, int lane)
{
    float2 value = transmission.Load(pixel, lane);
    return float2(nanBits(value.x) ? 1.0 : saturate(value.x),
                  nanBits(value.y) ? 0.0 : clamp(value.y, 0.0, halfMax));
}

float opacitySum(float through)
{
    return saturate(1.0 - through / float(max(samples.st_samples_hw, 1)));
}

// This fallback also handles unequal physical and logical sample counts.
[shader("fragment")]
Measurement alphaStochasticCurrentF(float4 position : SV_Position)
{
    int2 pixel = int2(position.xy);
    float opaque = opaqueDepth.Load(int3(pixel, 0));
    float4 sum = 0;
    float3 squares = 0;
    float alphaSquares = 0;
    float nearest = 1, farthest = 0;
    for (int lane = 0; lane < samples.st_samples_hw; ++lane)
    {
        float4 value = contribution(accumulation.Load(pixel, lane));
        sum += value;
        if (value.a > 1e-5)
        {
            squares += value.rgb * value.rgb / value.a;
            alphaSquares += value.a * value.a;
        }
        float depth = stochasticDepth.Load(pixel, lane);
        nearest = min(nearest, depth);
        if (depth < opaque - 1e-5) farthest = max(farthest, depth);
    }
    float2 tg = 0;
    for (int lane = 0; lane < samples.st_samples_hw; ++lane)
        tg += transmissionSample(pixel, lane);
    float opacity = opacitySum(tg.x);
    float4 average = sum / float(max(samples.st_samples, 1));
    float grain = 0;
    if (sum.a > 1e-5)
    {
        float3 mean = sum.rgb / sum.a;
        float3 spread = max(squares / sum.a - mean * mean, 0);
        float count = sum.a * sum.a / max(alphaSquares, 1e-10);
        grain = average.a * sqrt(max(spread.r, max(spread.g, spread.b)) / max(count - 1, 1));
    }
    bool drawn = any(sum != 0) || opacity != 0 || tg.y > 0 || grain != 0;
    Measurement value;
    value.colour = min(average, halfMax);
    value.auxiliary = float4(min(grain, halfMax), opacity, 1 - nearest,
                             nearest < opaque - 1e-5 ? 1 - farthest : 0);
    value.mask = float4(drawn ? 1 : 0, 0, 0, 0);
    return value;
}
