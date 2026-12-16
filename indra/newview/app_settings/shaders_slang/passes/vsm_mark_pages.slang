// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

// Stage 3.2: Screen-space Virtual Shadow Map page-request compute pass.
// Reads G-buffer depth at half resolution (2x2 pixel blocks) and marks every
// visible 128x128 VSM page for every shadowed light in the pixel's frustum cluster.

import core.bindings;
import core.gbuffer;
import core.vsm;
import lights.point_light;

[[vk::binding(0, 0)]] ConstantBuffer<PerViewUBO>         uView;
[[vk::binding(1, 0)]] StructuredBuffer<GpuLight>         bLights;
[[vk::binding(2, 0)]] StructuredBuffer<ClusterCell>      bClusterGrid;
[[vk::binding(3, 0)]] StructuredBuffer<uint>             bClusterIndices;
[[vk::binding(4, 0)]] StructuredBuffer<VsmLightMeta>     bVsmMeta;
[[vk::binding(6, 0)]] RWStructuredBuffer<uint>           bVsmPageReq;

[[vk::binding(8, 0)]] Sampler2D                          tGBufDepth;
[[vk::binding(10, 0)]] Sampler2D                         tGBufNormal;

uint computeClusterIndex(float2 uv, float viewZ)
{
    uint tx = min(uint(uv.x * float(kClusterTilesX)), kClusterTilesX - 1u);
    uint ty = min(uint(uv.y * float(kClusterTilesY)), kClusterTilesY - 1u);
    float nearZ = max(uView.clusterParams.x, 0.05);
    float invLogRange = 1.0 / max(uView.clusterParams.z, 1.0e-4);
    float z = max(-viewZ, nearZ);
    float sliceF = log(z / nearZ) * invLogRange * uView.clusterParams.w;
    uint tz = min(uint(max(sliceF, 0.0)), kClusterSlicesZ - 1u);
    return (tz * kClusterTilesY + ty) * kClusterTilesX + tx;
}

void markViewPage(uint viewIdx, float3 posView)
{
    VsmLightMeta meta = bVsmMeta[viewIdx];
    if (meta.pagesPerAxis == 0u)
    {
        return;
    }
    float4 clip = vsmClipPosition(meta, posView);
    if (clip.w <= 1.0e-5)
    {
        return;
    }
    float3 uvw = (clip.xyz / clip.w) * 0.5 + 0.5;
    if (any(uvw.xy < float2(-1.0e-5)) || any(uvw.xy > float2(1.00001)) || uvw.z <= 0.0 || uvw.z >= 1.0)
    {
        return;
    }
    uvw.xy = clamp(uvw.xy, float2(0.0), float2(0.99999994));
    float pagesF = float(meta.pagesPerAxis);
    uint px = min(uint(floor(uvw.x * pagesF)), meta.pagesPerAxis - 1u);
    uint py = min(uint(floor(uvw.y * pagesF)), meta.pagesPerAxis - 1u);
    uint pageIdx = meta.pageTableBase + py * meta.pagesPerAxis + px;
    uint dummy;
    InterlockedOr(bVsmPageReq[pageIdx], 1u, dummy);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void csMain(uint3 tid : SV_DispatchThreadID)
{
    // Half-resolution dispatch: each thread covers a 2x2 screen pixel block
    float2 px = float2(tid.xy * 2u) + float2(0.5, 0.5);
    if (px.x >= uView.viewport.x || px.y >= uView.viewport.y)
    {
        return;
    }

    float2 uv = px * uView.viewport.zw;
    float depth = tGBufDepth.SampleLevel(uv, 0.0).r;
    if (depth >= 0.999999)
    {
        return;
    }

    float3 normal = decodeSlNormal(tGBufNormal.SampleLevel(uv, 0.0));
    float3 posView = reconstructViewPos(uView.invProjMatrix, uv, depth);
    uint clusterIdx = computeClusterIndex(uv, posView.z);
    ClusterCell cell = bClusterGrid[clusterIdx];

    for (uint i = 0u; i < cell.count; ++i)
    {
        GpuLight gpuLight = bLights[bClusterIndices[cell.offset + i]];
        if (gpuLight.shadowViewBase < 0 || gpuLight.shadowViewCount <= 0)
        {
            continue;
        }
        float3 toLight = gpuLight.posViewRadius.xyz - posView;
        float radius = gpuLight.posViewRadius.w;
        if (dot(toLight, toLight) >= radius * radius)
        {
            continue;
        }

        if (gpuLight.lightType == kLightTypePoint && gpuLight.shadowViewCount >= 6)
        {
            float sinTheta;
            float scale = bVsmMeta[uint(gpuLight.shadowViewBase)].clipParams.w;
            float3 dir = toLight * rsqrt(max(dot(toLight, toLight), 1.0e-8));
            float3 posOff = vsmReceiver(posView, normal, dir, scale, sinTheta);
            float3 deltaWorld = mul(uView.viewToWorld, float4(posOff - gpuLight.posViewRadius.xyz, 0.0)).xyz;
            int face = pickCubeFace(deltaWorld);
            markViewPage(uint(gpuLight.shadowViewBase) + uint(face), posOff);
        }
        else
        {
            for (int f = 0; f < gpuLight.shadowViewCount; ++f)
            {
                markViewPage(uint(gpuLight.shadowViewBase + f), posView);
            }
        }
    }
}
