// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file avatarF.glsl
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

struct Mask
{
    float minimum_alpha;
    float mirror_flag;
    float4 clipPlane;
};
[[vk::binding(0, 0)]] ConstantBuffer<Mask> mask;
[[vk::binding(1, 0)]] Sampler2D<float4> diffuseMap;
[[vk::binding(2, 0)]] Sampler2D<float4> normalMap;
[[vk::binding(3, 0)]] Sampler2D<float4> specularMap;

float4 maskedDiffuse(float2 uv)
{
    float4 color = diffuseMap.Sample(uv);
    if (color.a < mask.minimum_alpha) discard;
    return float4(color.rgb, 0);
}

[shader("fragment")]
GBuffer avatarF(float3 vary_normal : TEXCOORD0, float2 vary_texcoord0 : TEXCOORD1, float3 vary_position : TEXCOORD2)
{
    mirrorClip(vary_position, mask.mirror_flag, mask.clipPlane);
    float4 color = maskedDiffuse(vary_texcoord0);
    return packGBufferRaw(color, float4(0), normalize(vary_normal), 0, GBufferAtmos, float3(0));
}

[shader("fragment")]
GBuffer impostorF(float2 vary_texcoord0 : TEXCOORD0)
{
    // An impostor already contains the encoded normal. Preserve its Z channel.
    GBuffer result;
    result.diffuse = maskedDiffuse(vary_texcoord0);
    result.specular = specularMap.Sample(vary_texcoord0);
    result.normal = float4(normalMap.Sample(vary_texcoord0).xyz, GBufferAtmos);
#if GBUFFER_EMISSIVE
    result.emissive = 0;
#endif
    return result;
}
