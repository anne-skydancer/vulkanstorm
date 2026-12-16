// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

import core.bindings;
import core.brdf;
import lights.light_common;
import lights.sun;
import lights.moon;
import lights.point_light;
import lights.projector;

// Stage 3 General Deferred Lighting Pass:
// Evaluates Sun, Moon, and Clustered Point Lights & Projectors through one unified BRDF.

[[vk::binding(13, 0)]] ConstantBuffer<PerViewUBO> uView; // kBindingPerViewUBO (core/bindings.slang)
[[vk::binding(1, 0)]] StructuredBuffer<GpuLight> bLights;
[[vk::binding(2, 0)]] StructuredBuffer<ClusterCell> bClusterGrid;
[[vk::binding(3, 0)]] StructuredBuffer<uint> bClusterIndices;

[[vk::binding(8, 0)]] Sampler2D sGbufDepth;
[[vk::binding(9, 0)]] Sampler2D sGbufAlbedo;
[[vk::binding(10, 0)]] Sampler2D sGbufNormal;

uint computeClusterIndex(float2 uv, float viewZ)
{
    uint tx = min(uint(uv.x * float(kClusterTilesX)), kClusterTilesX - 1);
    uint ty = min(uint(uv.y * float(kClusterTilesY)), kClusterTilesY - 1);
    float nearZ = max(uView.clusterParams.x, 0.05);
    float logRatio = max(uView.clusterParams.z, 1.0e-4);
    float sliceF = log(max(-viewZ, nearZ) / nearZ) * (float(kClusterSlicesZ) / logRatio);
    uint tz = min(uint(max(sliceF, 0.0)), kClusterSlicesZ - 1);
    return tx + ty * kClusterTilesX + tz * (kClusterTilesX * kClusterTilesY);
}

float3 reconstructViewPos(float2 uv, float depth)
{
    float4 ndc = float4(uv * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
    float4 view = mul(uView.invProjMatrix, ndc);
    return view.xyz / view.w;
}

float3 evaluateLight<L : ILight>(L light, SurfaceData surface)
{
    LightSample sample = light.evaluate(surface);
    // Stage 3.2 will replace vec3(1.0) with shadow_vsm.sampleVsm(sample, surface)
    return shadeDirect(surface, sample, float3(1.0));
}

[shader("fragment")]
float4 fsMain([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target0
{
    float depth = sGbufDepth.SampleLevel(uv, 0.0).r;
    if (depth >= 1.0)
    {
        return float4(0.0, 0.0, 0.0, 1.0);
    }

    float4 albedoRough = sGbufAlbedo.SampleLevel(uv, 0.0);
    float4 normMetal   = sGbufNormal.SampleLevel(uv, 0.0);

    SurfaceData surface;
    surface.posView    = reconstructViewPos(uv, depth);
    surface.normalView = normalize(normMetal.xyz * 2.0 - 1.0);
    surface.albedo     = albedoRough.rgb;
    surface.roughness  = clamp(albedoRough.a, 0.04, 1.0);
    surface.metallic   = clamp(normMetal.a, 0.0, 1.0);
    surface.isPbr      = 1.0;

    float3 total = float3(0.0);

    // 1. Directional lights (Sun & Moon as first-class peer modules)
    total += evaluateLight(SunLight(uView), surface);
    total += evaluateLight(MoonLight(uView), surface);

    // 2. Clustered local lights (Point Lights & Projectors)
    uint clusterIdx = computeClusterIndex(uv, surface.posView.z);
    ClusterCell cell = bClusterGrid[clusterIdx];
    for (uint i = 0; i < cell.count; ++i)
    {
        GpuLight gpuLight = bLights[bClusterIndices[cell.offset + i]];
        if (gpuLight.lightType == kLightTypePoint)
        {
            total += evaluateLight(PointLight(gpuLight), surface);
        }
        else
        {
            total += evaluateLight(ProjectorLight(gpuLight), surface);
        }
    }

    return float4(total, 1.0);
}
