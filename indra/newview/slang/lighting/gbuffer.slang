// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file class1/deferred/gbufferUtil.glsl
 *
 * $LicenseInfo:firstyear=2024&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2007, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

struct GBufferInfo
{
    float4 albedo, specular;
    float3 normal;
    float4 emissive;
    float gbufferFlag, envIntensity;
};

#ifndef SOFTEN
Sampler2D<float4> diffuseRect, specularRect;
#if EMISSIVE
Sampler2D<float4> emissiveRect;
#endif

float4 normalTexel(float2 uv) { __intrinsic_asm "getNormRaw"; }
float4 decode(float4 v) { __intrinsic_asm "decodeNormal"; }

GBufferInfo getGBuffer(float2 uv)
{
    __requirePrelude("vec4 getNormRaw(vec2);");
    __requirePrelude("vec4 decodeNormal(vec4);");
    GBufferInfo result;
    result.albedo = diffuseRect.Sample(uv);
    result.specular = specularRect.Sample(uv);
    float4 n = normalTexel(uv);
    result.normal = decode(n).xyz;
    result.envIntensity = n.b;
    result.gbufferFlag = n.w;
#if EMISSIVE
    result.emissive = emissiveRect.Sample(uv);
#else
    result.emissive = 0.;
#endif
    return result;
}

[shader("fragment")]
float4 checkSurface(float2 uv : TEXCOORD0) : SV_Target
{
    GBufferInfo gb = getGBuffer(uv);
    return gb.albedo + gb.specular + gb.emissive + float4(gb.normal * gb.envIntensity, gb.gbufferFlag);
}
#endif
