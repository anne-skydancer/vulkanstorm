// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer
Sampler2D shadow_st_raw;

int2 imageSize()
{
    uint width, height;
    shadow_st_raw.GetDimensions(width, height);
    return int2(width, height);
}

float4 resolved(int2 pixel, int2 size)
{
    __requirePrelude("vec4 shadow_resolve(ivec2, ivec2);");
    __intrinsic_asm "shadow_resolve";
}

[shader("fragment")]
float4 resolveFragment(float4 position : SV_Position) : SV_Target
{
    return resolved(int2(position.xy), imageSize());
}

[[vk::binding(0,0)]]
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> shadow_st_out;

[shader("compute")]
[numthreads(16, 16, 1)]
void resolveCompute(uint3 id : SV_DispatchThreadID)
{
    int2 size = imageSize();
    int2 pixel = int2(id.xy);
    if (any(pixel >= size)) return;
    shadow_st_out[pixel] = resolved(pixel, size);
}

Sampler2D shadow_st_resolved;
cbuffer Scale { float shadow_st_scale; };

[shader("fragment")]
float4 compose(float4 position : SV_Position) : SV_Target
{
    int3 pixel = int3(int2(position.xy), 0);
    float4 raw = shadow_st_raw.Load(pixel);
    float4 value = shadow_st_resolved.Load(pixel);
    return float4(value.r, raw.g, value.ba) * shadow_st_scale;
}
