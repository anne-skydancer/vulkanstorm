// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

module vsm;

import core.bindings;
import lights.point_light;

// Deterministic 12-tap golden-angle disc (xy = offset inside unit disc, z = normalized Gaussian weight).
// World/light-face locked so stationary shadows never crawl or shimmer during camera motion.
static const float3 kVsmPenumbraDisc[12] =
{
    float3( 0.1681,  0.0000, 0.1180),
    float3(-0.2194,  0.1998, 0.1112),
    float3( 0.0365, -0.3988, 0.1030),
    float3( 0.3653,  0.3125, 0.0947),
    float3(-0.5432, -0.0567, 0.0868),
    float3( 0.4227, -0.4648, 0.0797),
    float3(-0.0684,  0.6881, 0.0734),
    float3(-0.5948, -0.4533, 0.0679),
    float3( 0.7852,  0.1154, 0.0632),
    float3(-0.6290,  0.5731, 0.0593),
    float3( 0.1456, -0.8965, 0.0560),
    float3( 0.7398, -0.6195, 0.0868)
};

// The six views of a point light share one bias scale. Select the face and
// virtual page from the same offset position in both request and shading.
public float3 vsmReceiver(float3 pos, float3 normal, float3 lightDir, float scale, out float sinTheta)
{
    float ndotl = clamp(dot(normal, lightDir), 0.0, 1.0);
    sinTheta = sqrt(max(0.0, 1.0 - ndotl * ndotl));
    return pos + normal * (max(scale, 0.004) * (0.30 + 0.65 * sinTheta));
}

public uint computeClusterIndex(float2 uv, float viewZ, float4 clusterParams)
{
    uint tx = min(uint(uv.x * float(kClusterTilesX)), kClusterTilesX - 1);
    uint ty = min(uint(uv.y * float(kClusterTilesY)), kClusterTilesY - 1);
    float nearZ = max(clusterParams.x, 0.05);
    float logRatio = max(clusterParams.z, 1.0e-4);
    float sliceF = log(max(-viewZ, nearZ) / nearZ) * (float(kClusterSlicesZ) / logRatio);
    uint tz = min(uint(max(sliceF, 0.0)), kClusterSlicesZ - 1);
    return tx + ty * kClusterTilesX + tz * (kClusterTilesX * kClusterTilesY);
}

// Both passes must agree on projection, inclusive cube edges and virtual
// addressing, including when an adjacent page lives far away in the atlas.
public bool vsmProject(VsmLightMeta meta, float3 pos, out float2 page, out float depth, out float w)
{
    page = float2(0.0);
    depth = 0.0;
    float4 clip = vsmClipPosition(meta, pos);
    w = clip.w;
    if (meta.pagesPerAxis == 0u || w <= 1.0e-5) return false;
    float3 uvw = (clip.xyz / w) * 0.5 + 0.5;
    if (any(uvw.xy < float2(-1.0e-5)) || any(uvw.xy > float2(1.00001)) || uvw.z <= 0.0 || uvw.z >= 1.0)
        return false;
    page = clamp(uvw.xy, float2(0.0), float2(0.99999994)) * float(meta.pagesPerAxis);
    depth = uvw.z;
    return true;
}

public uint vsmPageIndex(VsmLightMeta meta, uint2 cell)
{
    return meta.pageTableBase + cell.y * meta.pagesPerAxis + cell.x;
}

float2 vsmPageOrigin(uint entry)
{
    uint phys = entry & kVsmPageIndexMask;
    return float2(phys % kVsmPoolPagesPerAxis, phys / kVsmPoolPagesPerAxis) * float(kVsmPageSize);
}

// Fetch a single virtual texel center `tap` (relative to `cell`'s 128x128 local coordinates),
// seamlessly crossing into resident adjacent virtual pages when `tap` steps outside [0, 128).
float vsmFetchVirtualTexel(VsmLightMeta meta,
                           uint2 cell,
                           float2 origin,
                           float2 local,
                           float2 tap,
                           float size,
                           float invAtlas,
                           StructuredBuffer<uint> vsmPageTable,
                           Sampler2D vsmAtlas,
                           out float2 deltaFromLocal)
{
    float2 sampleTexel = origin + tap;
    deltaFromLocal = tap - local;
    if (any(tap < float2(0.0)) || any(tap >= float2(size)))
    {
        float2 edge = clamp(tap, float2(0.5), float2(size - 0.5));
        sampleTexel = origin + edge;
        deltaFromLocal = edge - local;
        int2 next = int2(cell) + int2(floor(tap / size));
        if (all(next >= int2(0)) && all(next < int2(int(meta.pagesPerAxis))))
        {
            uint entry = vsmPageTable[vsmPageIndex(meta, uint2(next))];
            if ((entry & kVsmPageAllocatedBit) != 0u)
            {
                sampleTexel = vsmPageOrigin(entry) + fract(tap / size) * size;
                deltaFromLocal = tap - local;
            }
        }
    }
    return vsmAtlas.SampleLevel(sampleTexel * invAtlas, 0.0).r;
}

// Sub-texel continuous 2x2 bilinear PCF tap at floating-point page coordinate `local + offset`.
// Uses a single hardware GatherRed when inside the 128x128 page interior, and resolves individual
// corners across virtual neighbour pages near page boundaries.
float vsmBilinearPcfTap(VsmLightMeta meta,
                        uint2 cell,
                        float2 origin,
                        float2 local,
                        float2 offset,
                        float refBase,
                        float2 slope,
                        float slopePad,
                        bool safeInterior,
                        float size,
                        float invAtlas,
                        StructuredBuffer<uint> vsmPageTable,
                        Sampler2D vsmAtlas)
{
    float2 p = local + offset - 0.5;
    float2 baseIdx = floor(p);
    float2 fracUV = p - baseIdx;
    float2 baseTap = baseIdx + 0.5;

    float4 depths;
    float2 d00, d10, d01, d11;
    if (safeInterior)
    {
        // OpenGL GatherRed at (baseTap + 0.5): .w = (0,0), .z = (1,0), .y = (1,1), .x = (0,1)
        float4 g = vsmAtlas.GatherRed((origin + baseTap + 0.5) * invAtlas);
        depths = float4(g.w, g.z, g.x, g.y);
        d00 = baseTap - local;
        d10 = d00 + float2(1.0, 0.0);
        d01 = d00 + float2(0.0, 1.0);
        d11 = d00 + float2(1.0, 1.0);
    }
    else
    {
        depths.x = vsmFetchVirtualTexel(meta, cell, origin, local, baseTap,                    size, invAtlas, vsmPageTable, vsmAtlas, d00);
        depths.y = vsmFetchVirtualTexel(meta, cell, origin, local, baseTap + float2(1.0, 0.0), size, invAtlas, vsmPageTable, vsmAtlas, d10);
        depths.z = vsmFetchVirtualTexel(meta, cell, origin, local, baseTap + float2(0.0, 1.0), size, invAtlas, vsmPageTable, vsmAtlas, d01);
        depths.w = vsmFetchVirtualTexel(meta, cell, origin, local, baseTap + float2(1.0, 1.0), size, invAtlas, vsmPageTable, vsmAtlas, d11);
    }

    float4 refs = float4(
        refBase + dot(slope, d00) - slopePad * length(d00),
        refBase + dot(slope, d10) - slopePad * length(d10),
        refBase + dot(slope, d01) - slopePad * length(d01),
        refBase + dot(slope, d11) - slopePad * length(d11));

    float4 vis = step(refs, depths);
    float visLo = lerp(vis.x, vis.y, fracUV.x);
    float visHi = lerp(vis.z, vis.w, fracUV.x);
    return lerp(visLo, visHi, fracUV.y);
}

// Resolve each tap in virtual coordinates with contact-hardening penumbra filtering.
public float sampleVsmView(uint viewIdx,
                           float3 posOff,
                           float sinTheta,
                           float3 plane,
                           StructuredBuffer<VsmLightMeta> vsmMeta,
                           StructuredBuffer<uint> vsmPageTable,
                           Sampler2D vsmAtlas)
{
    VsmLightMeta meta = vsmMeta[viewIdx];
    float2 virtPage;
    float depth, w;
    if (!vsmProject(meta, posOff, virtPage, depth, w)) return 1.0;
    uint2 cell = uint2(virtPage);
    uint pageEntry = vsmPageTable[vsmPageIndex(meta, cell)];
    if ((pageEntry & kVsmPageAllocatedBit) == 0u) return 1.0;

    float size = float(kVsmPageSize);
    float2 local = fract(virtPage) * size;
    float2 origin = vsmPageOrigin(pageEntry);
    float2 center = floor(local) + 0.5;
    float2 centerTexel = origin + center;
    float invAtlas = 1.0 / float(kVsmPoolResolution);

    float nearZ = max(meta.clipParams.x, 0.01);
    float farZ  = max(meta.clipParams.y, nearZ + 0.5);
    float virtRes = max(meta.clipParams.z, 128.0);
    float c1 = (nearZ * farZ) / (farZ - nearZ);
    float zTex = c1 / max(w * virtRes, 1.0e-3);
    float2 axes = meta.viewProjCol0.xy * plane.x + meta.viewProjCol1.xy * plane.y
                + meta.viewProjCol2.xy * plane.z;
    float2 slope = clamp(axes * (2.0 * c1 / virtRes), -32.0 * zTex, 32.0 * zTex);
    float slopeMag = abs(slope.x) + abs(slope.y);

    bool hasPlane = any(plane != float3(0.0));
    float grazingFactor = sinTheta / max(1.0 - sinTheta * sinTheta + 0.10, 0.10);
    float zBias = hasPlane
        ? clamp(1.15 * zTex + 0.35 * slopeMag, 3.0e-6, 0.02)
        : clamp((1.75 + 2.25 * grazingFactor) * zTex, 1.0e-5, 0.02);
    float slopePad = hasPlane ? (0.16 * slopeMag) : (1.10 * zTex * (1.0 + 0.5 * grazingFactor));
    float refBase = depth - zBias;

    // 1. Blocker search: center texel + 4 inner (+/-1.4) + 8 outer octagon (radius 4.8, inscribed 4.43) taps
    // so 1-texel casters are never missed and the blocker search strictly encloses the entire penumbra disc
    // at every angle (0..360 deg), preventing any outer penumbra cutoff step.
    bool safeInterior = all(local >= float2(6.0)) && all(local <= float2(size - 6.0));
    float blockerWSum = 0.0;
    float blockerCount = 0.0;

    float d0 = vsmAtlas.SampleLevel(centerTexel * invAtlas, 0.0).r;
    float2 dc = center - local;
    if (d0 < 0.999999 && (refBase + dot(slope, dc) - slopePad * length(dc)) > d0)
    {
        blockerWSum += (nearZ * farZ) / max(farZ - d0 * (farZ - nearZ), 1.0e-4);
        blockerCount += 1.0;
    }

    static const float2 kSearchOffsets[12] =
    {
        float2( 1.35,  1.35),
        float2(-1.35,  1.35),
        float2( 1.35, -1.35),
        float2(-1.35, -1.35),
        float2( 4.80,  0.00),
        float2(-4.80,  0.00),
        float2( 0.00,  4.80),
        float2( 0.00, -4.80),
        float2( 3.40,  3.40),
        float2(-3.40,  3.40),
        float2( 3.40, -3.40),
        float2(-3.40, -3.40)
    };
    for (int s = 0; s < 12; ++s)
    {
        float2 tap = floor(local + kSearchOffsets[s]) + 0.5;
        float2 dTap;
        float ds;
        if (safeInterior)
        {
            ds = vsmAtlas.SampleLevel((origin + tap) * invAtlas, 0.0).r;
            dTap = tap - local;
        }
        else
        {
            ds = vsmFetchVirtualTexel(meta, cell, origin, local, tap, size, invAtlas, vsmPageTable, vsmAtlas, dTap);
        }
        if (ds < 0.999999 && (refBase + dot(slope, dTap) - slopePad * length(dTap)) > ds)
        {
            blockerWSum += (nearZ * farZ) / max(farZ - ds * (farZ - nearZ), 1.0e-4);
            blockerCount += 1.0;
        }
    }

    if (blockerCount == 0.0)
    {
        return 1.0;
    }

    // 2. Similar-triangles contact-hardening penumbra radius in virtual shadow texels:
    // razor-sharp at contact (w ~= avgBlockerW), smoothly softening up to 3.85 texels (strictly inside
    // the 4.43-texel octagon search radius so the penumbra fades smoothly all the way to 1.0).
    float avgBlockerW = blockerWSum / blockerCount;
    float emitterRadius = clamp(0.024 + 0.0022 * farZ, 0.024, 0.060);
    float penumbraWorld = emitterRadius * max(w - avgBlockerW, 0.0) / max(avgBlockerW, nearZ);
    float texelWorld = (2.0 * w) / virtRes;
    float filterRadius = clamp(1.10 + penumbraWorld / max(texelWorld, 1.0e-4), 1.10, 3.85);

    if (blockerCount >= 13.0 && filterRadius <= 3.10)
    {
        return 0.0;
    }

    // 3. 12-tap sub-texel continuous 2x2 bilinear PCF over the deterministic golden-angle penumbra disc.
    float lit = 0.0;
    for (int k = 0; k < 12; ++k)
    {
        float3 tapSpec = kVsmPenumbraDisc[k];
        lit += tapSpec.z * vsmBilinearPcfTap(meta, cell, origin, local, tapSpec.xy * filterRadius,
                                             refBase, slope, slopePad, safeInterior,
                                             size, invAtlas, vsmPageTable, vsmAtlas);
    }
    return clamp(lit, 0.0, 1.0);
}

// Sample a world-aligned 6-face point-light Virtual Shadow Map.
public float sampleVsmPointShadow(GpuLight gpuLight,
                                  float3 posView,
                                  float3 normalView,
                                  float3 lightDirView,
                                  float3 planeNormal,
                                  float4x4 viewToWorld,
                                  StructuredBuffer<VsmLightMeta> vsmMeta,
                                  StructuredBuffer<uint> vsmPageTable,
                                  Sampler2D vsmAtlas)
{
    if (gpuLight.shadowViewBase < 0 || gpuLight.shadowViewCount < 6)
    {
        return 1.0;
    }
    float sinTheta;
    float scale = vsmMeta[uint(gpuLight.shadowViewBase)].clipParams.w;
    // Must match vsm_mark_pages.slang bit-for-bit so cube-face selection and page requests agree everywhere.
    float3 posOff = vsmReceiver(posView, normalView, lightDirView, scale, sinTheta);
    float3 deltaView = posOff - gpuLight.posViewRadius.xyz;
    float distanceToPlane = -dot(planeNormal, deltaView);
    float3 plane = distanceToPlane > 1.0e-4 ? planeNormal / distanceToPlane : float3(0.0);
    float3 deltaWorld = mul(viewToWorld, float4(deltaView, 0.0)).xyz;
    int face = pickCubeFace(deltaWorld);
    return sampleVsmView(uint(gpuLight.shadowViewBase) + uint(face),
                         posOff, sinTheta, plane,
                         vsmMeta, vsmPageTable, vsmAtlas);
}
