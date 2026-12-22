// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file sunLightV.glsl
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
 * @file sunLightF.glsl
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
 * @file class2/deferred/sunLightSSAOF.glsl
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

// Each channel is used independently. Cloud attenuation and the primary
// light's handover are still evaluated by the lighting and shadow libraries.
struct SunLight
{
    float4 clip : SV_Position;
    float2 vary_fragcoord : TEXCOORD0;
};

[shader("vertex")]
SunLight sunLight(float3 position : POSITION)
{
    SunLight v;
    v.clip = float4(position, 1.);
    v.vary_fragcoord = v.clip.xy * .5 + .5;
    return v;
}

float4 positionAt(float2 uv) { __intrinsic_asm "getPosition"; }
float4 normalAt(float2 uv) { __intrinsic_asm "getNorm"; }
float primary(float3 p, float3 n, float2 uv) { __intrinsic_asm "sampleDirectionalShadow"; }
float spot(float3 p, float3 n, int index, float2 uv) { __intrinsic_asm "sampleSpotShadow"; }
float occlusion(float4 p, float3 n, float2 uv) { __intrinsic_asm "calcAmbientOcclusion"; }

[shader("fragment")]
float4 sunResolve(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    __requirePrelude("vec4 getPosition(vec2);");
    __requirePrelude("vec4 getNorm(vec2);");
    __requirePrelude("float sampleDirectionalShadow(vec3, vec3, vec2);");
    __requirePrelude("float sampleSpotShadow(vec3, vec3, int, vec2);");
    float2 uv = vary_fragcoord;
    float4 p = positionAt(uv);
    float3 n = normalAt(uv).xyz;
    float4 result;
    result.r = primary(p.xyz, n, uv);
#if SSAO
    __requirePrelude("float calcAmbientOcclusion(vec4, vec3, vec2);");
    result.g = occlusion(p, n, uv);
#else
    result.g = 1.;
#endif
    result.b = spot(p.xyz, n, 0, uv);
    result.a = spot(p.xyz, n, 1, uv);
    return clamp(result, 0., 1.);
}
