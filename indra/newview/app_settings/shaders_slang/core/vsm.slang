// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

module vsm;

import core.bindings;
import lights.point_light;

static const float2 kVsmPcfDisc[8] = {
    float2(+0.3535534, +0.0000000),
    float2(-0.4515445, +0.4136517),
    float2(+0.0691161, -0.7875425),
    float2(+0.5691423, +0.7423455),
    float2(-0.9211254, -0.1629346),
    float2(+0.8725605, -0.5550516),
    float2(-0.2918551, +1.0856861),
    float2(-0.5566016, -1.0717021)
};

float vsmIGN(float2 p)
{
    return fract(52.9829189 * fract(0.06711056 * p.x + 0.00583715 * p.y));
}

// Sample a single Virtual Shadow Map view using its 128x128 physical page in the VSM atlas.
// Always evaluates the exact center tap first (so 1-3 texel casters never disappear), followed
// by an 8-tap rotated Vogel PCF clamped strictly inside the physical page's interior.
public float sampleVsmView(uint viewIdx,
                           float3 posView,
                           float3 normalView,
                           float3 lightDirView,
                           float2 fragCoord,
                           StructuredBuffer<VsmLightMeta> vsmMeta,
                           StructuredBuffer<uint> vsmPageTable,
                           Sampler2D vsmAtlas)
{
    VsmLightMeta meta = vsmMeta[viewIdx];
    if (meta.pagesPerAxis == 0u)
    {
        return 1.0;
    }

    // Receiver-normal + slope offset scaled by virtual texel size at the receiver distance.
    float ndotl = clamp(dot(normalView, lightDirView), 0.0, 1.0);
    float sinTheta = sqrt(max(0.0, 1.0 - ndotl * ndotl));
    float biasScale = max(meta.clipParams.w, 0.004);
    float3 posOff = posView + normalView * (biasScale * (0.35 + 0.65 * sinTheta));

    float4 clip = mul(meta.viewProj, float4(posOff, 1.0));
    if (clip.w <= 1.0e-5)
    {
        return 1.0;
    }
    float3 ndc = clip.xyz / clip.w;
    float3 uvw = ndc * 0.5 + 0.5;
    if (any(uvw.xy <= float2(0.0)) || any(uvw.xy >= float2(1.0)) || uvw.z <= 0.0 || uvw.z >= 1.0)
    {
        return 1.0;
    }

    float pagesF = float(meta.pagesPerAxis);
    float2 virtPage = uvw.xy * pagesF;
    uint px = min(uint(floor(virtPage.x)), meta.pagesPerAxis - 1u);
    uint py = min(uint(floor(virtPage.y)), meta.pagesPerAxis - 1u);
    uint pageEntry = vsmPageTable[meta.pageTableBase + py * meta.pagesPerAxis + px];
    if ((pageEntry & kVsmPageAllocatedBit) == 0u)
    {
        return 1.0;
    }

    uint physIdx = pageEntry & kVsmPageIndexMask;
    uint physX = (physIdx & (kVsmPoolPagesPerAxis - 1u)) * kVsmPageSize;
    uint physY = (physIdx / kVsmPoolPagesPerAxis) * kVsmPageSize;

    float2 localUv = fract(virtPage);
    float2 pageOrigin = float2(float(physX), float(physY));
    float2 pageMin = pageOrigin + float2(0.5, 0.5);
    float2 pageMax = pageOrigin + float2(float(kVsmPageSize) - 0.5, float(kVsmPageSize) - 0.5);
    float2 centerTexel = clamp(pageOrigin + localUv * float(kVsmPageSize), pageMin, pageMax);

    float invAtlas = 1.0 / float(kVsmPoolResolution);
    // Perspective-correct depth bias scaled to ~1.2 virtual texels at the receiver's linear depth,
    // preventing both shadow acne near the light and peter-panning/detached shadows at 5-15 m.
    float nearZ = max(meta.clipParams.x, 0.01);
    float farZ  = max(meta.clipParams.y, nearZ + 0.5);
    float virtRes = max(meta.clipParams.z, 128.0);
    float c1 = (nearZ * farZ) / (farZ - nearZ);
    float zTex = c1 / max(clip.w * virtRes, 1.0e-3);
    float zBias = clamp((1.2 + 1.5 * sinTheta) * zTex, 1.0e-5, 0.0025);
    float refZ = uvw.z - zBias;

    // Center tap first (guarantees fine casters are never skipped)
    float d0 = vsmAtlas.SampleLevel(centerTexel * invAtlas, 0.0).r;
    float lit = (refZ <= d0) ? 1.0 : 0.0;

    float ang = vsmIGN(fragCoord) * 6.2831853;
    float ca = cos(ang);
    float sa = sin(ang);
    float filterRadiusTexels = 1.35;

    for (int k = 0; k < 8; ++k)
    {
        float2 d = kVsmPcfDisc[k];
        float2 rotD = float2(ca * d.x - sa * d.y, sa * d.x + ca * d.y) * filterRadiusTexels;
        float2 sampleTexel = clamp(centerTexel + rotD, pageMin, pageMax);
        float ds = vsmAtlas.SampleLevel(sampleTexel * invAtlas, 0.0).r;
        lit += (refZ <= ds) ? 1.0 : 0.0;
    }
    return lit * (1.0 / 9.0);
}

// Sample a world-aligned 6-face point-light Virtual Shadow Map.
public float sampleVsmPointShadow(GpuLight gpuLight,
                                  float3 posView,
                                  float3 normalView,
                                  float3 lightDirView,
                                  float2 fragCoord,
                                  float4x4 viewToWorld,
                                  StructuredBuffer<VsmLightMeta> vsmMeta,
                                  StructuredBuffer<uint> vsmPageTable,
                                  Sampler2D vsmAtlas)
{
    if (gpuLight.shadowViewBase < 0 || gpuLight.shadowViewCount < 6)
    {
        return 1.0;
    }
    float3 deltaView = posView - gpuLight.posViewRadius.xyz;
    float3 deltaWorld = mul(viewToWorld, float4(deltaView, 0.0)).xyz;
    int face = pickCubeFace(deltaWorld);
    return sampleVsmView(uint(gpuLight.shadowViewBase) + uint(face),
                         posView, normalView, lightDirView, fragCoord,
                         vsmMeta, vsmPageTable, vsmAtlas);
}
