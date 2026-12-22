// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer
// Shared by the fragment and compute shadow resolves. The viewer links
// history sampling and neighborhood validation from the stochastic engine.
Sampler2D shadow_st_raw;
Sampler2D shadow_st_history;
Sampler2D depthMap;

cbuffer History
{
    float3 shadow_st_channel_valid;
    float stoch_weight;
    float4x4 inv_proj;
};

bool hasHistory() { __intrinsic_asm "stoch_has_history"; }
bool reproject(int2 pixel, float z, int2 size, out float4 clip, out float2 uv)
{
    __intrinsic_asm "stoch_reproject";
}
float readHistory(Sampler2D history, float2 uv, int2 size, float expected, int channel, out float4 previous)
{
    __intrinsic_asm "stoch_history_bilinear";
}
void neighborhood(int2 pixel, int2 size, float4 current, out float4 low, out float4 high)
{
    __intrinsic_asm "stoch_neighbourhood";
}
float4 accumulate(float4 previous, float4 low, float4 high, float4 current, float4 weight)
{
    __intrinsic_asm "stoch_accumulate_w";
}

float4 stoch_current(int2 pixel)
{
    return shadow_st_raw.Load(int3(pixel, 0));
}

float linearDepth(int2 pixel, int2 size, float z)
{
    float2 xy = (float2(pixel) + .5) / float2(size) * 2. - 1.;
    float4 p = mul(float4(xy, 2. * z - 1., 1.), inv_proj);
    return -p.z / p.w;
}

float4 shadow_resolve(int2 pixel, int2 size)
{
    __requirePrelude("bool stoch_has_history();");
    __requirePrelude("bool stoch_reproject(ivec2, float, ivec2, out vec4, out vec2);");
    __requirePrelude("float stoch_history_bilinear(sampler2D, vec2, ivec2, float, int, out vec4);");
    __requirePrelude("void stoch_neighbourhood(ivec2, ivec2, vec4, out vec4, out vec4);");
    __requirePrelude("vec4 stoch_accumulate_w(vec4, vec4, vec4, vec4, vec4);");
    float4 current = stoch_current(pixel);
    float z = depthMap.Load(int3(pixel, 0)).r;
    float depth = linearDepth(pixel, size, z);
    float4 result = float4(current.r, depth, current.ba);
    if (z < 1. && hasHistory())
    {
        float4 clip;
        float2 uv;
        if (reproject(pixel, z, size, clip, uv))
        {
            float4 previous;
            if (readHistory(shadow_st_history, uv, size, clip.w * depth, 1, previous) >= .25)
            {
                float4 low, high;
                neighborhood(pixel, size, current, low, high);
                float4 weight = float4(shadow_st_channel_valid.x > .5 ? stoch_weight : 1., 1.,
                                       shadow_st_channel_valid.y > .5 ? stoch_weight : 1.,
                                       shadow_st_channel_valid.z > .5 ? stoch_weight : 1.);
                float4 value = accumulate(previous, low, high, current, weight);
                result = float4(value.r, depth, value.ba);
            }
        }
    }
    return result;
}

[shader("fragment")]
float4 checkHistory(nointerpolation int2 pixel : TEXCOORD0, nointerpolation int2 size : TEXCOORD1) : SV_Target
{
    return shadow_resolve(pixel, size);
}
