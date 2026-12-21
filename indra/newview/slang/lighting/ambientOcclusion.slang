// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file class1/deferred/aoUtil.glsl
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

Sampler2D<float4> noiseMap;
Sampler2D<float> depthMap;
cbuffer Ambient
{
    float ssao_radius, ssao_max_radius, ssao_factor, ssao_factor_inv;
    float4x4 inv_proj;
    float2 screen_res;
};

float3 ambientPosition(float2 uv)
{
    float depth = depthMap.Sample(uv);
    float4 p = mul(float4(uv * 2. - 1., 2. * depth - 1., 1.), inv_proj);
    return p.xyz / p.w;
}

float2 ambientTap(int i)
{
    float2 taps[8] = {
        float2(-1, 0) * .125 * .125,
        float2(1, 0) * .250 * .250,
        float2(0, 1) * .375 * .375,
        float2(0, -1) * .500 * .500,
        float2(.7071, .7071) * .625 * .625,
        float2(-.7071, -.7071) * .750 * .750,
        float2(-.7071, .7071) * .875 * .875,
        float2(.7071, -.7071)
    };
    return taps[i] / screen_res;
}

float calcAmbientOcclusion(float4 pos, float3 n, float2 uv)
{
    float2 axis = noiseMap.Sample(uv * (screen_res / 128.)).xy;
    float hidden = 0., points = 0.;
    float scale = min(ssao_radius / -pos.z, ssao_max_radius);
    for (int i = 0; i < 8; ++i)
    {
        float2 tc = uv + scale * reflect(ambientTap(i), axis);
        float3 p = ambientPosition(tc);
        float3 delta = pos.xyz - p;
        float above = dot(p - .05 * n - pos.xyz, n) > 0. ? 1. : 0.;
        hidden += above * min(1. / dot(delta, delta), ssao_factor_inv);
        points += delta.z > -1. ? 1. : 0.;
    }
    hidden = min(ssao_factor * hidden / points, 1.);
    return min(max(1. - (points > 0. ? 1. : 0.) * hidden, 0.), 1.);
}

[shader("fragment")]
float checkAO(float4 pos : TEXCOORD0, float3 n : TEXCOORD1, float2 uv : TEXCOORD2) : SV_Target
{
    return calcAmbientOcclusion(pos, n, uv);
}
