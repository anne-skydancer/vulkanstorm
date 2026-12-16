// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

import core.bindings;

// Stage 3 Clustered Deferred Lighting: bins active Point Lights & Projectors
// into a 16 x 9 x 24 logarithmic view-frustum cluster grid.

[[vk::binding(13, 0)]] ConstantBuffer<PerViewUBO> uView; // kBindingPerViewUBO (core/bindings.slang)
[[vk::binding(1, 0)]] StructuredBuffer<GpuLight> bLights;
[[vk::binding(2, 0)]] RWStructuredBuffer<ClusterCell> bClusterGrid;
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> bClusterIndices;

float3 unprojectNdcToView(float2 ndc, float zNdc)
{
    float4 p = mul(uView.invProjMatrix, float4(ndc, zNdc, 1.0));
    return p.xyz / p.w;
}

float3 rayIntersectZPlane(float3 rayDir, float zPlane)
{
    return rayDir * (zPlane / rayDir.z);
}

bool sphereIntersectsAabb(float3 center, float radius, float3 aabbMin, float3 aabbMax)
{
    float3 closest = clamp(center, aabbMin, aabbMax);
    float3 d = center - closest;
    return dot(d, d) <= (radius * radius);
}

[shader("compute")]
[numthreads(8, 4, 2)]
void csMain(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= kClusterTilesX || tid.y >= kClusterTilesY || tid.z >= kClusterSlicesZ)
    {
        return;
    }

    uint clusterIdx = tid.x + tid.y * kClusterTilesX + tid.z * (kClusterTilesX * kClusterTilesY);
    uint baseOffset = clusterIdx * kMaxLightsPerCluster;

    float nearZ = max(uView.clusterParams.x, 0.05);
    float farZ  = max(uView.clusterParams.y, nearZ + 1.0);
    float slices = float(kClusterSlicesZ);

    // Exponential depth slice bounds in right-handed view space (-Z forward)
    float zNear = -nearZ * pow(farZ / nearZ, float(tid.z) / slices);
    float zFar  = -nearZ * pow(farZ / nearZ, float(tid.z + 1) / slices);

    float2 tileMinNdc = (float2(tid.xy) / float2(kClusterTilesX, kClusterTilesY)) * 2.0 - 1.0;
    float2 tileMaxNdc = (float2(tid.xy + uint2(1, 1)) / float2(kClusterTilesX, kClusterTilesY)) * 2.0 - 1.0;

    float3 minDir = unprojectNdcToView(tileMinNdc, -1.0);
    float3 maxDir = unprojectNdcToView(tileMaxNdc, -1.0);

    float3 p00 = rayIntersectZPlane(minDir, zNear);
    float3 p01 = rayIntersectZPlane(minDir, zFar);
    float3 p10 = rayIntersectZPlane(maxDir, zNear);
    float3 p11 = rayIntersectZPlane(maxDir, zFar);

    float3 aabbMin = min(min(p00, p01), min(p10, p11));
    float3 aabbMax = max(max(p00, p01), max(p10, p11));

    uint count = 0;
    uint totalLights = uView.lightCount;
    for (uint i = 0; i < totalLights && count < kMaxLightsPerCluster; ++i)
    {
        GpuLight l = bLights[i];
        if (sphereIntersectsAabb(l.posViewRadius.xyz, l.posViewRadius.w, aabbMin, aabbMax))
        {
            bClusterIndices[baseOffset + count] = i;
            ++count;
        }
    }

    ClusterCell cell;
    cell.offset = baseOffset;
    cell.count  = count;
    bClusterGrid[clusterIdx] = cell;
}
