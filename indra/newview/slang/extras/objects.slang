// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file bumpF.glsl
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

import gbuffer;

// The linked viewer lighting permutation writes the fragment output itself.
void shade() { __intrinsic_asm "default_lighting"; }

[shader("fragment")]
void litF()
{
    __requirePrelude("void default_lighting();");
    shade();
}

struct Object
{
    float4 color;
    float4 clipPlane;
    float minimum_alpha;
    float mirror_flag;
};
[[vk::binding(0, 0)]] ConstantBuffer<Object> object;
[[vk::binding(1, 0)]] Sampler2D<float4> diffuseMap;
[[vk::binding(2, 0)]] Sampler2D<float4> texture0;
[[vk::binding(3, 0)]] Sampler2D<float4> texture1;

[shader("fragment")]
float4 simpleColorF(float4 vertex_color : COLOR0) : SV_Target
{
    return vertex_color;
}

[shader("fragment")]
float4 bumpF(float2 vary_texcoord0 : TEXCOORD0, float2 vary_texcoord1 : TEXCOORD1,
             float3 vary_position : TEXCOORD2) : SV_Target
{
    mirrorClip(vary_position, object.mirror_flag, object.clipPlane);
    float first = texture0.Sample(vary_texcoord0).a;
    float second = texture1.Sample(vary_texcoord1).a;
    return max(float4(first + (1.0 - second) - 0.5), 0);
}

[shader("fragment")]
float4 impostorF(float2 vary_texcoord0 : TEXCOORD0) : SV_Target
{
    float4 color = diffuseMap.Sample(vary_texcoord0);
    if (color.a < object.minimum_alpha) discard;
    return max(color, 0);
}

[shader("fragment")]
float4 previewF(float4 vertex_color : COLOR0, float2 vary_texcoord0 : TEXCOORD0) : SV_Target
{
    return max(diffuseMap.Sample(vary_texcoord0) * vertex_color, 0);
}

[shader("fragment")]
float4 previewPhysicsF(float2 vary_texcoord0 : TEXCOORD0) : SV_Target
{
    return max(diffuseMap.Sample(vary_texcoord0) * object.color, 0);
}
