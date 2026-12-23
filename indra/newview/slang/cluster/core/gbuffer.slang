// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

module gbuffer;

import core.bindings;
import lights.light_common;

// Matches LLShaderMgr::loadShaderFile GBUFFER_FLAG_HAS_PBR = 0.67, tolerance 0.1
public static const float kGbufferFlagHasPbr = 0.67;

public bool hasGbufferFlag(float flagVal, float flagConst)
{
    return abs(flagVal - flagConst) < 0.1;
}

// Exact match to deferred/globalF.glsl decodeNormal()
public float3 decodeSlNormal(float4 normRaw)
{
    float2 fenc = normRaw.xy * 4.0 - 2.0;
    float f = dot(fenc, fenc);
    float g = sqrt(max(1.0 - f * 0.25, 0.0));
    return normalize(float3(fenc * g, 1.0 - f * 0.5));
}

// Exact match to SL srgb_to_linear()
public float3 srgbToLinear(float3 c)
{
    float3 lo = c / 12.92;
    float3 hi = pow(max((c + 0.055) / 1.055, float3(0.0)), float3(2.4));
    return float3(
        c.r <= 0.04045 ? lo.r : hi.r,
        c.g <= 0.04045 ? lo.g : hi.g,
        c.b <= 0.04045 ? lo.b : hi.b);
}

public float3 reconstructViewPos(float4x4 invProj, float2 uv, float depth)
{
    float4 ndc = float4(uv * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
    float4 pos = mul(invProj, ndc);
    return pos.xyz / pos.w;
}

public struct SlGBuffer
{
    public SurfaceData surface;
    public float4      specular;     // Classic: sRGB spec color + shininess in .a; PBR: ORM in .rgb
    public bool        isPbr;
};

public SlGBuffer decodeSlGBuffer(float4x4 invProj, float2 uv, float depth, float4 diffRaw, float4 normRaw, float4 specRaw)
{
    SlGBuffer gb;
    gb.isPbr              = hasGbufferFlag(normRaw.w, kGbufferFlagHasPbr);
    gb.specular           = specRaw;
    gb.surface.posView    = reconstructViewPos(invProj, uv, depth);
    gb.surface.normalView = decodeSlNormal(normRaw);
    gb.surface.albedo     = diffRaw.rgb;
    // Let pbrPunctual apply the same 8/255 floor as the direct path.
    gb.surface.roughness  = gb.isPbr ? specRaw.g : 0.5;
    gb.surface.metallic   = gb.isPbr ? clamp(specRaw.b, 0.0, 1.0) : 0.0;
    gb.surface.isPbr      = gb.isPbr ? 1.0 : 0.0;
    return gb;
}
