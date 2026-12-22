// SPDX-License-Identifier: GPL-3.0-or-later
#include "surfaceDraw.slang"

struct Ocean
{
    float2 waveDir1;
    float2 waveDir2;
    float time;
    float3 eyeVec;
    float waterHeight;
    float3 lightDir;
    int above_water;
};
[[vk::binding(5, 0)]] ConstantBuffer<Ocean> ocean;

[shader("vertex")]
float4 waterV(float3 position : POSITION, out float4 refCoord : TEXCOORD0,
              out float4 littleWave : TEXCOORD1, out float4 view : TEXCOORD2,
              out float3 vary_position : TEXCOORD3, out float3 vary_light_dir : TEXCOORD4,
              out float3 vary_tangent : TEXCOORD5, out float3 vary_normal : TEXCOORD6,
              out float2 vary_fragcoord : TEXCOORD7) : SV_Position
{
    float4 point = float4(position, 1);
    float4 clip = mul(point, draw.modelview_projection_matrix);
    vary_position = mul(point, draw.modelview_matrix).xyz;
    vary_light_dir = mul(ocean.lightDir, draw.normal_matrix);
    vary_normal = mul(float3(0, 0, 1), draw.normal_matrix);
    vary_tangent = mul(float3(1, 0, 0), draw.normal_matrix);
    vary_fragcoord = 0; // Unused by both the water and underwater fragments.

    // Clip geometry at its original position. Only the wave phase clamps
    // to the horizon. Atmosphere instead uses the ray/plane intersection.
    float3 ray = position - ocean.eyeVec;
    float distanceXY = length(ray.xy);
    float2 phase = ocean.eyeVec.xy + ray.xy / distanceXY * min(distanceXY, 2560.0);
    phase.x += (cos(phase.x * 0.08) + sin(phase.y * 0.02)) * 6.0;
    float3 intersection = ray * (ocean.waterHeight / ray.z);
    atmosphere(mul(float4(intersection, 1), draw.modelview_matrix).xyz);

    float2 large = phase * 0.04 + ocean.waveDir1 * ocean.time * 0.055;
    littleWave.xy = phase * float2(0.45, 0.9) + ocean.waveDir2 * ocean.time * 0.13;
    littleWave.zw = phase * float2(0.1, 0.2) + ocean.waveDir1 * ocean.time * 0.1;
    view = float4(ray, large.y);
    refCoord = float4(clip.xyz + float3(0, 0, 0.2), large.x);
    return clip;
}

__target_intrinsic(glsl, "setAtmosAttenuation")
void transmission(float3 color);
__target_intrinsic(glsl, "setAdditiveColor")
void scattering(float3 color);

[shader("vertex")]
float4 waterHazeV(float3 position : POSITION, out float4 vary_fragcoord : TEXCOORD0) : SV_Position
{
    float4 clip = float4(position, 1);
    if (ocean.above_water > 0) clip = mul(clip, draw.modelview_projection_matrix);
    transmission(float3(1));
    scattering(float3(0));
    vary_fragcoord = clip;
    return clip;
}
