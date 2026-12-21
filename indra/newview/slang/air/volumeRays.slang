// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Anne Skydancer. The live trace and history must
// address precisely the same checkerboard on odd or cropped targets.
#include "history.slang"

__target_intrinsic(glsl, "cv_trace")
void trace(float3 direction, float jitter, bool still,
           out float3 color, out float transmission, out float depth);
__target_intrinsic(glsl, "cv_to_height")
float toHeight(float3 origin, float3 direction, float altitude);
__target_intrinsic(glsl, "cv_density")
float density(float3 p, int band, bool detailed);

float3 directionAt(float2 pixel)
{
    float2 ndc = pixel / frames.cv_sizes.xy * 2.0 - 1.0;
    float4 projected = mul(float4(ndc, 1, 1), frames.cv_inv_vp);
    return normalize(projected.xyz / projected.w).xzy;
}

float gradientNoise(float2 cell)
{
    return frac(52.9829189 * frac(0.06711056 * cell.x + 0.00583715 * cell.y));
}

#ifdef CLOUDS_VOL_STILL
[shader("fragment")]
float4 cloudsVolTraceF(float4 pixel : SV_Position) : SV_Target
{
    float3 ray = directionAt(pixel.xy);
    float2 photoPixel = float2(int2(pixel.xy)) + frames.cv_frame.yz;
    int count = max(int(frames.cv_frame.w), 1);
    float3 color = 0;
    float transmission = 0;
    for (int i = 0; i < count; ++i)
    {
        float3 rgb;
        float visibility, depth;
        trace(ray, frac(gradientNoise(photoPixel) + float(i) / float(count)), true, rgb, visibility, depth);
        color += rgb;
        transmission += visibility;
    }
    return float4(color / float(count), transmission / float(count));
}
#else
struct TraceResult
{
    float4 color : SV_Target0;
    float4 depth : SV_Target1;
};

[shader("fragment")]
TraceResult cloudsVolTraceF(float4 pixel : SV_Position)
{
    TraceResult result;
    uint2 tile = uint2(pixel.xy);
    if (!nearSky(tile, 4))
    {
        result.color = float4(0, 0, 0, -1);
        result.depth = 0;
        return result;
    }
    uint frame = uint(frames.cv_frame.x);
    uint2 selected = min(tile * 2u + checker(frame), uint2(frames.cv_sizes.zw) - 1u);
    float3 ray = directionAt((float2(selected) + 0.5) * (frames.cv_sizes.xy / frames.cv_sizes.zw));
    float jitter = frac(gradientNoise(float2(selected)) + float(frame) * 0.618034);
    float3 rgb;
    float visibility, distance;
    trace(ray, jitter, false, rgb, visibility, distance);
    result.color = float4(rgb, visibility);
    result.depth = distance;
    return result;
}
#endif

struct Ground
{
    float4 cv_map;
    float4 cv_layer[3];
    float4 cv_shape[3];
    float4 cv_place[3];
    float4 cvs_map;
    float4 cvs_light;
    float4 ctm_optics;
};
[[vk::binding(6, 0)]] ConstantBuffer<Ground> ground;

// The ground map stores direct transmittance and the diffuse remainder.
// Sample each band along the light direction, independent of camera tilt.
[shader("fragment")]
float4 cloudShadowVolF(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    float2 map = ground.cvs_map.xy + vary_fragcoord * ground.cvs_map.z;
    float3 origin = float3(map.x, 0, map.y);
    float3 light = ground.cvs_light.xyz;
    if (light.y < 0.05) light = normalize(float3(light.x, 0.05, light.z));
    float tau = 0.0;
    int count = int(ground.cv_map.w);
    for (int band = 0; band < 3; ++band)
    {
        if (band >= count) break;
        float start = max(toHeight(origin, light, ground.cv_layer[band].x), 0.0);
        float end = toHeight(origin, light, ground.cv_layer[band].y);
        int steps = int(ground.cv_place[band].w) == 0 ? 16 : 6;
        float width = max(end - start, 0.0) / float(steps);
        float column = 0;
        for (int i = 0; i < steps; ++i)
        {
            float3 point = origin + light * (start + width * (float(i) + 0.5));
            column += density(point, band, false) * width;
        }
        tau += column * ground.cv_shape[band].x;
    }
    float beam = exp(-ground.ctm_optics.y * tau);
    float total = 1.0 / (1.0 + ground.ctm_optics.z * tau);
    return float4(beam, max(total - beam, 0.0), 0, 1);
}
