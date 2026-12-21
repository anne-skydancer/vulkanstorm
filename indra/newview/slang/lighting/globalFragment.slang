// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file class1/deferred/globalF.glsl
 *
 * $LicenseInfo:firstyear=2024&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2024, Linden Research, Inc.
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

cbuffer GlobalFragment
{
    float mirror_flag;
    float4 clipPlane;
};

void mirrorClip(float3 pos)
{
    if (mirror_flag > 0. && dot(pos, clipPlane.xyz) + clipPlane.w < 0.) discard;
}

float4 encodeNormal(float3 n, float environment, float flag)
{
    float scale = sqrt(8. * n.z + 8.);
    return float4(n.xy / scale + .5, environment, flag);
}

float4 decodeNormal(float4 packed)
{
    float2 encoded = packed.xy * 4. - 2.;
    float d = dot(encoded, encoded);
    float scale = sqrt(1. - d / 4.);
    // The viewer reads the material flag from the raw texel.
    return float4(encoded * scale, 1. - d / 2., 0.);
}

[shader("fragment")]
float4 checkGlobal(float3 n : TEXCOORD0, float2 uv : TEXCOORD1) : SV_Target
{
    mirrorClip(n);
    return decodeNormal(encodeNormal(n, uv.x, uv.y));
}
