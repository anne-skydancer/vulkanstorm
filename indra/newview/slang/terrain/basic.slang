// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file treeF.glsl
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
 * @file class1\deferred\terrainF.glsl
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

#include "surface.slang"

Sampler2D<float4> diffuseMap, detail_0, detail_1, detail_2, detail_3, alpha_ramp;
cbuffer Tree
{
    float minimum_alpha;
};

[shader("fragment")]
Surface treeF(float4 vertex_color : COLOR0, float3 vary_normal : TEXCOORD0,
              float2 vary_texcoord0 : TEXCOORD1, float3 vary_position : TEXCOORD2)
{
    surfaceInterface();
    mirror(vary_position);
    float4 texel = diffuseMap.Sample(vary_texcoord0);
    if (texel.a < minimum_alpha) discard;
    Surface result;
    result.albedo = float4(vertex_color.rgb * texel.rgb, 0.);
    result.material = 0.;
    result.normal = encode(normalize(vary_normal), 0., atmosFlag());
    result.emissive = 0.;
    return result;
}

[shader("fragment")]
Surface terrainF(float3 pos : TEXCOORD0, float3 vary_normal : TEXCOORD1,
                 float4 vary_texcoord0 : TEXCOORD2, float4 vary_texcoord1 : TEXCOORD3)
{
    surfaceInterface();
    mirror(pos);
    float2 uv = vary_texcoord0.xy;
    float4 c0 = detail_0.Sample(uv);
    float4 c1 = detail_1.Sample(uv);
    float4 c2 = detail_2.Sample(uv);
    float4 c3 = detail_3.Sample(uv);
    float x = alpha_ramp.Sample(vary_texcoord0.zw).a;
    float y = alpha_ramp.Sample(vary_texcoord1.xy).a;
    float z = alpha_ramp.Sample(vary_texcoord1.zw).a;
    float4 base = lerp(lerp(c3, c2, y), lerp(c1, c0, x), z);
    Surface result;
    result.albedo = max(float4(base.xyz, 0.), 0.);
    result.material = float4(0., 0., 0., -1.);
    result.normal = encode(normalize(vary_normal), 0., atmosFlag());
    result.emissive = 0.;
    return result;
}
