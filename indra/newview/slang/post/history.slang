// SPDX-License-Identifier: GPL-3.0-or-later
// Stochastic transparency in Vulkanstorm, copyright (C) 2026 Anne Skydancer.
// Grain and temporal weights from Aurora Viewer PR 3663 (Gaalrauch / Rohacan Hirons).
struct Temporal
{
    float4x4 stoch_reproj;
    float stoch_weight;
    int stoch_history_valid;
    int motionHistory;
};
[[vk::binding(5, 0)]] ConstantBuffer<Temporal> temporal;
[[vk::binding(6, 0)]] Sampler2D<float4> alpha_st_history;
[[vk::binding(7, 0)]] Sampler2D<float4> alpha_st_aux;
[[vk::binding(8, 0)]] Sampler2D<float2> alpha_st_extra;
[[vk::binding(9, 0)]] Sampler2D<float> alpha_st_mask;

int2 dimensions()
{
    uint width, height;
    alpha_st_history.GetDimensions(width, height);
    return int2(width, height);
}

float frameWeight(float3 color, float noise)
{
    float peak = max(color.r, max(color.g, color.b));
    float quiet = 0.004 * max(peak, 0.05);
    float q2 = quiet * quiet;
    return clamp(2 * q2 / (noise * noise + q2), temporal.stoch_weight, 1.0);
}

float rejectHistory(float previous, float opacity, float spread)
{
    float change = clamp((abs(previous - opacity) - 0.004) / 0.012, 0.0, 1.0);
    float motion = clamp((spread - 0.25) / 0.5, 0.0, 1.0);
    return max(change, motion);
}

bool validColor(float4 value)
{
    return all((asuint(value) & 0x7f800000u) != 0x7f800000u);
}

bool stoch_reproject(int2 pixel, float depth, int2 size, out float4 clip, out float2 previous)
{
    float2 center = (float2(pixel) + 0.5) / float2(size);
    clip = mul(float4(center * 2 - 1, depth * 2 - 1, 1), temporal.stoch_reproj);
    previous = 0;
    if (clip.w <= 0) return false;
    previous = clip.xy / clip.w * 0.5 + 0.5;
    return !(any(previous < 0) || any(previous >= 1));
}

bool projectHistory(int2 pixel, float depth, int2 size, out float2 previous)
{
    float4 clip;
    return stoch_reproject(pixel, depth, size, clip, previous) && validColor(clip);
}

float st_grain_reach(float noise, float weight, float rejected)
{
    return max(0.5 * noise * lerp(sqrt(weight / (2.0 - weight)), 1.0, rejected), 1e-6);
}

float st_like_total(float a, float b)
{
    return max(1.0 - abs(a - b) / 0.004, 0.0);
}

float previousOpacity(float2 uv, int2 size)
{
    float2 location = uv * float2(size) - 0.5;
    int2 base = int2(floor(location));
    float2 mix = location - float2(base);
    int2 last = size - 1;
    float a = alpha_st_extra.Load(int3(clamp(base, 0, last), 0)).x;
    float b = alpha_st_extra.Load(int3(clamp(base + int2(1, 0), 0, last), 0)).x;
    float c = alpha_st_extra.Load(int3(clamp(base + int2(0, 1), 0, last), 0)).x;
    float d = alpha_st_extra.Load(int3(clamp(base + int2(1, 1), 0, last), 0)).x;
    return lerp(lerp(a, b, mix.x), lerp(c, d, mix.x), mix.y);
}

float4 cubicHistory(float2 uv, int2 size)
{
    float2 location = uv * float2(size);
    int2 center = int2(location);
    float2 offset = location - (float2(center) + 0.5);
    offset = select(abs(offset) < (1.0 / 64), float2(0), offset);
    if (all(offset == 0)) return alpha_st_history.Load(int3(center, 0));
    int2 left = int2(offset < 0);
    int2 base = center - left;
    float2 t = offset + float2(left);
    float2 weights[4] = {
        t * (-0.5 + t * (1.0 - 0.5 * t)),
        1.0 + t * t * (-2.5 + 1.5 * t),
        t * (0.5 + t * (2.0 - 1.5 * t)),
        t * t * (-0.5 + 0.5 * t)
    };
    float4 sum = 0;
    for (int j = 0; j < 4; ++j)
    {
        for (int i = 0; i < 4; ++i)
        {
            float w = weights[i].x * weights[j].y;
            if (w == 0) continue;
            int2 pixel = clamp(base + int2(i - 1, j - 1), 0, size - 1);
            float4 value = alpha_st_history.Load(int3(pixel, 0));
            sum += (validColor(value) ? value : float4(0)) * w;
        }
    }
    return sum;
}
