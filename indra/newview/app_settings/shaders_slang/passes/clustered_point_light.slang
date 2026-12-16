// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

import core.bindings;
import core.gbuffer;
import core.brdf;
import core.vsm;
import lights.light_common;
import lights.point_light;

// Stage 3.1 + 3.2 Clustered Deferred Point-Light Pass with Virtual Shadow Maps:
// Shades all point lights in the pixel's 3D frustum cluster in a single pass,
// sampling on-demand 128x128 VSM pages whenever shadowViewBase >= 0.

[[vk::binding(0, 0)]] ConstantBuffer<PerViewUBO>     uView;
[[vk::binding(1, 0)]] StructuredBuffer<GpuLight>     bLights;
[[vk::binding(2, 0)]] StructuredBuffer<ClusterCell>  bClusterGrid;
[[vk::binding(3, 0)]] StructuredBuffer<uint>         bClusterIndices;
[[vk::binding(4, 0)]] StructuredBuffer<VsmLightMeta> bVsmMeta;
[[vk::binding(5, 0)]] StructuredBuffer<uint>         bVsmPageTable;

[[vk::binding(8, 0)]]  Sampler2D sDepth;
[[vk::binding(9, 0)]]  Sampler2D sDiffuse;
[[vk::binding(10, 0)]] Sampler2D sNormal;
[[vk::binding(11, 0)]] Sampler2D sSpecular;
[[vk::binding(12, 0)]] Sampler2D sLightFunc;
[[vk::binding(13, 0)]] Sampler2D sVsmAtlas;

[shader("fragment")]
float4 fsMain([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target0
{
    float depth = sDepth.SampleLevel(uv, 0.0).r;
    // Take derivatives while the whole quad is active. Deriving these
    // inside the per-light loop would mix different lights at cluster edges.
    float3 posView = reconstructViewPos(uView.invProjMatrix, uv, depth);
    float3 dxPos = ddx(posView);
    float3 dyPos = ddy(posView);
    float3 plane = cross(dxPos, dyPos);
    if (depth >= 1.0)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float4 diffRaw = sDiffuse.SampleLevel(uv, 0.0);
    float4 normRaw = sNormal.SampleLevel(uv, 0.0);
    float4 specRaw = sSpecular.SampleLevel(uv, 0.0);

    SlGBuffer gb = decodeSlGBuffer(posView, diffRaw, normRaw, specRaw);

    uint clusterIdx = computeClusterIndex(uv, gb.surface.posView.z, uView.clusterParams);
    ClusterCell cell = bClusterGrid[clusterIdx];
    if (cell.count == 0)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float3 n = gb.surface.normalView;
    // Orient geometric plane toward the camera (visible receivers satisfy dot(N_geo, posView) < 0),
    // reject depth-discontinuity silhouettes, and preserve slope correction across normal-mapped floors.
    float planeLenSq = dot(plane, plane);
    float maxStepSq = max(dot(dxPos, dxPos), dot(dyPos, dyPos));
    float distSq = max(dot(gb.surface.posView, gb.surface.posView), 0.25);
    if (planeLenSq > 1.0e-20 && maxStepSq < 0.06 * distSq)
    {
        plane *= rsqrt(planeLenSq);
        if (dot(plane, gb.surface.posView) > 0.0) plane = -plane;
        if (!(dot(plane, n) > 0.15)) plane = float3(0.0);
    }
    else
    {
        plane = float3(0.0);
    }
    float3 v = normalize(-gb.surface.posView);
    float nv = max(dot(n, v), 1.0e-4);

    float3 classicDiff = gb.isPbr ? float3(0.0) : srgbToLinear(gb.surface.albedo);
    float3 classicSpec = gb.isPbr ? float3(0.0) : srgbToLinear(gb.specular.rgb);
    float  classicShin = gb.specular.a;

    float3 finalColor = float3(0.0);
    for (uint i = 0; i < cell.count; ++i)
    {
        GpuLight gpuLight = bLights[bClusterIndices[cell.offset + i]];
        PointLight pl = PointLight(gpuLight);
        LightSample ls = pl.evaluate(gb.surface);
        if (!ls.valid)
        {
            continue;
        }

        float shadow = 1.0;
        if (gpuLight.shadowViewBase >= 0)
        {
            shadow = sampleVsmPointShadow(gpuLight, gb.surface.posView, n, ls.dir, plane,
                                          uView.viewToWorld, bVsmMeta, bVsmPageTable, sVsmAtlas);
            if (shadow <= 0.001)
            {
                continue;
            }
        }

        if (gb.isPbr)
        {
            // Match pointLightF.glsl:114-133 exactly (3.25 balance factor + pbrPunctual + clamp(0..10))
            float3 f0 = float3(0.04);
            float3 diffuseColor = gb.surface.albedo * (float3(1.0) - f0) * (1.0 - gb.surface.metallic);
            float3 specularColor = lerp(f0, gb.surface.albedo, gb.surface.metallic);
            float3 intensity = ls.radiance * 3.25 * shadow;
            float nlPbr;
            float3 diffPunc;
            float3 specPunc;
            pbrPunctual(diffuseColor, specularColor, gb.surface.roughness, gb.surface.metallic, n, v, ls.dir, nlPbr, diffPunc, specPunc);
            finalColor += intensity * clamp(nlPbr * (diffPunc + specPunc), float3(0.0), float3(10.0));
        }
        else
        {
            float nl = dot(n, ls.dir);
            if (nl <= 0.0)
            {
                continue;
            }
            finalColor += ls.radiance * shadow * nl * classicDiff;

            if (classicShin > 0.0)
            {
                float3 h = normalize(ls.dir + v);
                float nh = dot(n, h);
                if (nh > 0.0)
                {
                    float vh = max(dot(v, h), 1.0e-4);
                    float litSpec = min(nl * 6.0, 1.0);
                    float fres = pow(clamp(1.0 - vh, 0.0, 1.0), 5.0) * 0.4 + 0.5;
                    float gtDenom = 2.0 * nh;
                    float gt = max(0.0, min(gtDenom * nv / vh, gtDenom * nl / vh));
                    float lf = sLightFunc.SampleLevel(float2(nh, classicShin), 0.0).r;
                    float scol = fres * lf * gt / max(nh * nl, 1.0e-4);
                    finalColor += (ls.radiance * shadow * litSpec) * scol * classicSpec;
                }
            }
        }
    }

    float finalScale = ((uView.flags & 1u) != 0u) ? 0.9 : 1.0; // bit 0 = classic_mode
    return float4(max(finalColor * finalScale, float3(0.0)), 0.0);
}
