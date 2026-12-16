// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

module bindings;

// Global buffer & binding contract mirrored 1:1 with indra/newview/llslangbindings.h.
// Explicit float4 / float4x4 layouts ensure identical std140/std430 alignment on
// OpenGL 4.6 Core and Vulkan 1.3.

public static const uint kClusterTilesX       = 16;
public static const uint kClusterTilesY       = 9;
public static const uint kClusterSlicesZ      = 24;
public static const uint kClusterCount        = kClusterTilesX * kClusterTilesY * kClusterSlicesZ;
public static const uint kMaxLightsPerCluster = 64;

public static const int kLightTypePoint       = 0;
public static const int kLightTypeProjector   = 1;

public static const uint kVsmPageSize          = 128;
public static const uint kVsmPoolPagesPerAxis  = 32;
public static const uint kVsmPoolResolution    = kVsmPageSize * kVsmPoolPagesPerAxis;
public static const uint kVsmPageAllocatedBit  = 0x80000000u;
public static const uint kVsmPageIndexMask     = 0x0000FFFFu;

public struct PerViewUBO
{
    public float4x4 viewMatrix;
    public float4x4 projMatrix;
    public float4x4 invProjMatrix;
    public float4x4 viewToWorld;
    public float4   cameraPos;       // xyz = agent-space origin, w = nearClip
    public float4   viewport;        // xy = width/height, zw = 1/width, 1/height
    public float4   clusterParams;   // x = nearClip, y = farClip, z = log(far/near), w = slicesZ
    public float4   sunDir;          // xyz = view-space unit dir toward sun, w = angular radius (rad)
    public float4   sunRadiance;     // rgb = linear incident radiance, a = shadowViewBase (-1 = none)
    public float4   moonDir;         // xyz = view-space unit dir toward moon, w = angular radius (rad)
    public float4   moonRadiance;    // rgb = linear incident radiance, a = shadowViewBase (-1 = none)
    public uint     lightCount;
    public uint     frameIndex;
    public uint     flags;
    public uint     pad0;
};

public struct GpuLight
{
    public float4 posViewRadius;     // xyz = view-space position, w = light radius (m)
    public float4 colorFalloff;      // rgb = linear color * scale, w = falloff exponent
    public float4 dirCosOuter;       // xyz = view-space spot forward (unit), w = cos(outerHalfAngle)
    public float4 spotParams;        // x = ambiance, y = emitterRadius (m), z = focus, w = unused
    public int    lightType;         // 0 = point, 1 = projector
    public int    shadowViewBase;    // base index in VsmLightMetaSSBO (-1 = unshadowed)
    public int    shadowViewCount;   // 6 for point cubemap, 1 or 5 for projector
    public int    projectorTexId;    // projector texture slot (-1 = none)
};

public struct ClusterCell
{
    public uint offset;
    public uint count;
};

public struct VsmLightMeta
{
    // Four GLM columns at offsets 0, 16, 32, 48. A nested SSBO matrix can
    // have a different major order from the generated GLSL buffer default.
    public float4 viewProjCol0;
    public float4 viewProjCol1;
    public float4 viewProjCol2;
    public float4 viewProjCol3;
    public float4   clipParams;      // x = nearClip, y = farClip, z = virtualRes, w = biasScale
    public uint     pageTableBase;   // base index in VsmPageTableSSBO
    public uint     pagesPerAxis;    // virtualRes / 128
    public uint     flags;           // bit 0 = ortho, bit 1 = hasTransmittance
    public uint     pad0;
};

// Shared by page requests and shading. Preserve the 96-byte VsmLightMeta ABI.
public float4 vsmClipPosition(VsmLightMeta meta, float3 posView)
{
    return meta.viewProjCol0 * posView.x + meta.viewProjCol1 * posView.y
         + meta.viewProjCol2 * posView.z + meta.viewProjCol3;
}
