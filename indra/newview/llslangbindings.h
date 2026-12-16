// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

#pragma once

#include <cstdint>

namespace vkstorm::slang
{

// Global binding contract mirrored 1:1 with shaders_slang/core/bindings.slang.
// All structs use explicit float[4] / float[16] POD fields (never glm::vec3 or glm::mat3)
// so std140/std430 layout is identical under OpenGL 4.6 Core and Vulkan 1.3.

inline constexpr uint32_t kBindingPerViewUBO        = 0;
inline constexpr uint32_t kBindingLightListSSBO     = 1;
inline constexpr uint32_t kBindingClusterGridSSBO   = 2;
inline constexpr uint32_t kBindingClusterIndexSSBO  = 3;
inline constexpr uint32_t kBindingVsmLightMetaSSBO  = 4;
inline constexpr uint32_t kBindingVsmPageTableSSBO  = 5;
inline constexpr uint32_t kBindingVsmPageReqSSBO    = 6;
inline constexpr uint32_t kBindingSkinPaletteSSBO   = 7;

inline constexpr uint32_t kClusterTilesX            = 16;
inline constexpr uint32_t kClusterTilesY            = 9;
inline constexpr uint32_t kClusterSlicesZ           = 24;
inline constexpr uint32_t kClusterCount             = kClusterTilesX * kClusterTilesY * kClusterSlicesZ;
inline constexpr uint32_t kMaxLightsPerCluster      = 64;
inline constexpr uint32_t kMaxGpuLights             = 1024;

inline constexpr uint32_t kLightTypePoint           = 0;
inline constexpr uint32_t kLightTypeProjector       = 1;

inline constexpr uint32_t kVsmPageSize              = 128;
inline constexpr uint32_t kVsmPoolPagesPerAxis      = 64;
inline constexpr uint32_t kVsmMaxPhysicalPages      = kVsmPoolPagesPerAxis * kVsmPoolPagesPerAxis; // 4096 pages (8192x8192 D32F)
inline constexpr uint32_t kVsmPoolResolution        = kVsmPageSize * kVsmPoolPagesPerAxis;         // 8192
inline constexpr uint32_t kVsmMaxViews              = 768;                                         // 128 point lights * 6 cube faces
inline constexpr uint32_t kVsmPointPagesPerAxis     = 4;                                           // default 512x512 virtual per cube face
inline constexpr uint32_t kVsmMaxPointPagesPerAxis  = 8;                                           // up to 1024x1024 virtual per cube face (near tier)
inline constexpr uint32_t kVsmMaxVirtualPages       = 65536;                                       // 128 lights * 6 faces * 64 max pages = 49152 <= 65536
inline constexpr uint32_t kVsmPageAllocatedBit      = 0x80000000u;
inline constexpr uint32_t kVsmPageIndexMask         = 0x0000FFFFu;

struct alignas(16) PerViewUBO
{
    float viewMatrix[16];
    float projMatrix[16];
    float invProjMatrix[16];
    float viewToWorld[16];
    float cameraPos[4];       // xyz = agent-space origin, w = nearClip
    float viewport[4];        // xy = width/height, zw = 1/width, 1/height
    float clusterParams[4];   // x = nearClip, y = farClip, z = log(far/near), w = slicesZ
    float sunDir[4];          // xyz = view-space unit dir toward sun, w = angular radius (rad)
    float sunRadiance[4];     // rgb = linear incident radiance, a = shadowViewBase (-1 = none)
    float moonDir[4];         // xyz = view-space unit dir toward moon, w = angular radius (rad)
    float moonRadiance[4];    // rgb = linear incident radiance, a = shadowViewBase (-1 = none)
    uint32_t lightCount;      // active lights in LightListSSBO
    uint32_t frameIndex;
    uint32_t flags;
    uint32_t pad0;
};
static_assert(sizeof(PerViewUBO) == 384, "PerViewUBO must match std140 layout (384 bytes)");

struct alignas(16) GpuLight
{
    float posViewRadius[4];   // xyz = view-space position, w = light radius (m)
    float colorFalloff[4];    // rgb = linear color * scale, w = falloff exponent
    float dirCosOuter[4];     // xyz = view-space spot forward (unit), w = cos(outerHalfAngle) (0 for point)
    float spotParams[4];      // x = ambiance, y = emitterRadius (m), z = focus, w = unused
    int32_t lightType;        // 0 = point, 1 = projector
    int32_t shadowViewBase;   // base index in VsmLightMetaSSBO (-1 = unshadowed)
    int32_t shadowViewCount;  // 6 for point cubemap, 1 or 5 for projector
    int32_t projectorTexId;   // projector texture slot (-1 = none)
};
static_assert(sizeof(GpuLight) == 80, "GpuLight must match std430 layout (80 bytes)");

struct alignas(8) ClusterCell
{
    uint32_t offset;
    uint32_t count;
};
static_assert(sizeof(ClusterCell) == 8, "ClusterCell must match std430 layout (8 bytes)");

struct alignas(16) VsmLightMeta
{
    float viewProj[16];       // view-space -> shadow clip space
    float clipParams[4];      // x = nearClip, y = farClip, z = virtualRes, w = biasScale
    uint32_t pageTableBase;   // base index in VsmPageTableSSBO
    uint32_t pagesPerAxis;    // virtualRes / 128
    uint32_t flags;           // bit 0 = ortho, bit 1 = hasTransmittance
    uint32_t pad0;
};
static_assert(sizeof(VsmLightMeta) == 96, "VsmLightMeta must match std430 layout (96 bytes)");

} // namespace vkstorm::slang
