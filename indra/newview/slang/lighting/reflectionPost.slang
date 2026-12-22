// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file class3/deferred/screenSpaceReflPostV.glsl
 *
 * $LicenseInfo:firstyear=2007&license=viewerlgpl$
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
/**
 * @file class3/deferred/screenSpaceReflPostF.glsl
 *
 * $LicenseInfo:firstyear=2007&license=viewerlgpl$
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

cbuffer PostReflection
{
    float4x4 inv_proj;
};
Sampler2D<float4> specularRect, diffuseRect, diffuseMap;

struct ReflectedVertex
{
    float4 clip : SV_Position;
    float2 vary_fragcoord : TEXCOORD0;
    float3 camera_ray : TEXCOORD1;
};

[shader("vertex")]
ReflectedVertex reflectionVertex(float3 position : POSITION)
{
    ReflectedVertex v;
    v.clip = float4(position, 1.);
    v.vary_fragcoord = v.clip.xy * .5 + .5;
    float4 ray = mul(float4(v.clip.xy, 1., 1.), inv_proj);
    v.camera_ray = ray.xyz / ray.w;
    return v;
}

float4 surfaceNormal(float2 uv) { __intrinsic_asm "getNorm"; }
float depthAt(float2 uv) { __intrinsic_asm "getDepth"; }
float4 surfacePosition(float2 uv, float depth) { __intrinsic_asm "getPositionWithDepth"; }
bool hasPBR(float f) { __intrinsic_asm "GET_GBUFFER_FLAG($0, GBUFFER_FLAG_HAS_PBR)"; }
float reflectionValue(int total, float2 uv, float3 p, float3 n, inout float4 value,
                      Sampler2D<float4> frame, float gloss) { __intrinsic_asm "tapScreenSpaceReflection"; }

[shader("fragment")]
float4 reflectionFragment(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    __requirePrelude("vec4 getNorm(vec2);");
    __requirePrelude("float getDepth(vec2);");
    __requirePrelude("vec4 getPositionWithDepth(vec2, float);");
    __requirePrelude("float tapScreenSpaceReflection(int, vec2, vec3, vec3, inout vec4, sampler2D, float);");
    float2 uv = vary_fragcoord;
    float4 n = surfaceNormal(uv);
    float3 p = surfacePosition(uv, depthAt(uv)).xyz;
    float3 spec = specularRect.Sample(uv).rgb;
    float3 base = diffuseRect.Sample(uv).rgb;
    float4 colour = diffuseMap.Sample(uv);
    if (hasPBR(n.w)) spec = lerp(float3(.04), base, spec.b);
    float4 value = 0.;
    float weight = reflectionValue(4, uv, p, n.xyz, value, diffuseMap, 0.);
    value.rgb *= spec;
    return max(colour + value * weight, 0.);
}
