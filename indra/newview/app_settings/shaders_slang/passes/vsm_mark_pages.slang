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

void requestPage(uint pageIdx)
{
    uint dummy;
    InterlockedOr(bVsmPageReq[pageIdx], 1u, dummy);
}

void markViewPage(uint viewIdx, float3 posView)
{
    VsmLightMeta meta = bVsmMeta[viewIdx];
    float2 page;
    float depth, w;
    if (!vsmProject(meta, posView, page, depth, w)) return;

    uint2 cell = uint2(page);
    requestPage(vsmPageIndex(meta, cell));
    // Request adjacent virtual pages (including diagonal at corners) whenever a receiver
    // falls within the 6-texel penumbra filter halo of a 128x128 virtual page border.
    const float kHalo = 6.0;
    float2 texel = fract(page) * float(kVsmPageSize);
    int2 step = int2(texel < float2(kHalo)) * -1 + int2(texel >= float2(float(kVsmPageSize) - kHalo));
    uint2 other = uint2(clamp(int2(cell) + step, int2(0), int2(int(meta.pagesPerAxis) - 1)));
    if (other.x != cell.x) requestPage(vsmPageIndex(meta, uint2(other.x, cell.y)));
    if (other.y != cell.y) requestPage(vsmPageIndex(meta, uint2(cell.x, other.y)));
    if (all(other != cell)) requestPage(vsmPageIndex(meta, other));
}

void markSamplePixel(uint2 pxCoord)
{
    float2 px = float2(pxCoord) + 0.5;
    float2 uv = px * uView.viewport.zw;
    float depth = tGBufDepth.SampleLevel(uv, 0.0).r;
    if (depth >= 1.0)
    {
        return;
    }

    float3 normal = decodeSlNormal(tGBufNormal.SampleLevel(uv, 0.0));
    float3 posView = reconstructViewPos(uView.invProjMatrix, uv, depth);
    uint clusterIdx = computeClusterIndex(uv, posView.z, uView.clusterParams);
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
        float dist = length(toLight);
        if (dist >= radius || dist <= 1.0e-4)
        {
            continue;
        }

        if (gpuLight.lightType == kLightTypePoint && gpuLight.shadowViewCount >= 6)
        {
            float sinTheta;
            float scale = bVsmMeta[uint(gpuLight.shadowViewBase)].clipParams.w;
            float3 dir = toLight / dist;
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

[shader("compute")]
[numthreads(8, 8, 1)]
void csMain(uint3 tid : SV_DispatchThreadID)
{
    // Sample both diagonal pixels of each 2x2 block per dispatch so full screen
    // coverage completes in 2 frames instead of 4 and 1-px grazing receivers stay warm.
    uint2 base = tid.xy * 2u;
    uint2 size = uint2(uView.viewport.xy);
    if (any(base >= size)) return;
    uint parity = uView.frameIndex & 1u;
    uint2 p0 = base + uint2(parity, 0u);
    uint2 p1 = base + uint2(1u - parity, 1u);
    markSamplePixel(min(p0, size - 1u));
    if (all(p1 < size))
    {
        markSamplePixel(p1);
    }
}
