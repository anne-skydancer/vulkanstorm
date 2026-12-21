// SPDX-License-Identifier: GPL-3.0-or-later
// Stochastic transparency in Vulkanstorm, copyright (C) 2026 Anne Skydancer.
// Temporal filtering from Aurora Viewer PR 3663 (Gaalrauch / Rohacan Hirons).
#include "history.slang"

bool stoch_has_history()
{
    return temporal.stoch_history_valid != 0;
}

float st_box_widen(float grain)
{
    return grain;
}

float4 stoch_history_nearest(float2 uv, int2 size)
{
    return alpha_st_history.Load(int3(int2(uv * float2(size)), 0));
}

float stoch_history_bilinear(float2 uv, int2 size, float depth, int channel, out float4 history)
{
    float2 location = uv * float2(size) - 0.5;
    int2 base = int2(floor(location));
    float2 t = location - float2(base);
    history = 0;
    float fraction = 0;
    for (int i = 0; i < 4; ++i)
    {
        int2 delta = int2(i & 1, i >> 1);
        float4 value = alpha_st_history.Load(int3(clamp(base + delta, 0, size - 1), 0));
        float weight = (delta.x == 1 ? t.x : 1 - t.x) * (delta.y == 1 ? t.y : 1 - t.y);
        float keep = abs(value[channel] - depth) <= 0.02 * depth + 0.02 ? 1 : 0;
        history += value * (weight * keep);
        fraction += weight * keep;
    }
    if (fraction > 0) history /= fraction;
    return fraction;
}

// Each display program supplies its own source. The validation entry
// exercises the same callback using the synthetic current-frame image.
[[vk::binding(10, 0)]] Sampler2D<float4> validationFrame;
float4 stoch_current(int2 pixel)
{
    return validationFrame.Load(int3(pixel, 0));
}

void stoch_neighbourhood(int2 pixel, int2 size, float4 value, out float4 lo, out float4 hi)
{
    lo = value;
    hi = value;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            float4 tap = stoch_current(clamp(pixel + int2(x, y), 0, size - 1));
            lo = min(lo, tap);
            hi = max(hi, tap);
        }
    }
}

float4 stoch_accumulate(float4 history, float4 lo, float4 hi, float4 current)
{
    return lerp(clamp(history, lo, hi), current, temporal.stoch_weight);
}

float4 stoch_accumulate_w(float4 history, float4 lo, float4 hi, float4 current, float4 weight)
{
    return lerp(clamp(history, lo, hi), current, weight);
}

// Compile all exports in a full validation module. The adapter publishes
// the library with sampler parameters for both fragment and compute users.
[shader("fragment")]
float4 validateHistory(float4 p : SV_Position) : SV_Target
{
    int2 pixel = int2(p.xy);
    const int2 size = int2(37, 51);
    float2 uv;
    float4 pp;
    if (!stoch_has_history() || !stoch_reproject(pixel, p.z, size, pp, uv)) return 0;
    float4 history;
    float kept = stoch_history_bilinear(uv, size, pp.w, 1, history);
    float4 current = stoch_current(pixel);
    float4 lo, hi;
    stoch_neighbourhood(pixel, size, current, lo, hi);
    float weight = frameWeight(current.rgb, p.x);
    float rejected = rejectHistory(kept, current.a, p.y);
    float width = st_grain_reach(st_box_widen(p.w), weight, rejected);
    float4 a = stoch_accumulate(history, lo, hi, current);
    float4 b = stoch_accumulate_w(cubicHistory(uv, size), lo, hi, current, p);
    return validColor(history) ? lerp(a, b, st_like_total(width, kept)) : stoch_history_nearest(uv, size);
}
