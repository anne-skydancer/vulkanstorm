// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file blurLightF.glsl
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

struct Filter
{
    float dist_factor;
    float2 delta;
    float2 screen_res;
    float3 kern[4];
    float kern_scale;
};
[[vk::binding(0, 0)]] ConstantBuffer<Filter> blur;
[[vk::binding(1, 0)]] Sampler2D<float4> lightMap;

float4 scenePosition(float2 uv) { __intrinsic_asm "getPosition"; }
float4 sceneNormal(float2 uv) { __intrinsic_asm "getNorm"; }

[shader("vertex")]
float4 blurLightV(float3 position : POSITION, out float2 vary_fragcoord : TEXCOORD0) : SV_Position
{
    vary_fragcoord = position.xy * 0.5 + 0.5;
    return float4(position, 1);
}

[shader("fragment")]
float4 blurLightF(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    __requirePrelude("vec4 getPosition(vec2);");
    __requirePrelude("vec4 getNorm(vec2);");
    float2 uv = vary_fragcoord;
    float3 n = sceneNormal(uv).xyz;
    float3 p = scenePosition(uv).xyz;
    float2 stepUV = blur.kern_scale * blur.delta / (1 + n.xy * n.xy);
    stepUV /= max(-p.z * blur.dist_factor, 1);
    float2 denominator = blur.kern[0].xy;
    float4 color = denominator.xyxx * lightMap.Sample(uv);
    float tolerance = p.z * p.z * 0.00005;
    float2 center = uv * blur.screen_res;
    float phase = frac(0.5 * (center.x + center.y)) * 2;
    center += (phase - 0.5) * blur.kern[1].z * stepUV * 0.5;

    float3 samples[7];
    $for (k in Range(4)) samples[k * 2] = blur.kern[k];
    $for (k in Range(3)) samples[k * 2 + 1] = (samples[k * 2] + samples[k * 2 + 2]) * 0.5;
    // Keep positive and negative taps in their original accumulation order.
    for (int side = 0; side < 2; ++side)
    {
        for (int i = 1; i < 7; ++i)
        {
            float2 offset = samples[i].z * stepUV * 2;
            float2 tap = (side == 0 ? center + offset : center - offset) / blur.screen_res;
            float d = dot(n, scenePosition(tap).xyz - p);
            if (d * d <= tolerance)
            {
                color += lightMap.Sample(tap) * samples[i].xyxx;
                denominator += samples[i].xy;
            }
        }
    }
    return max(color / denominator.xyxx, 0);
}
