// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file normgenF.glsl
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

struct Bump
{
    float stepX;
    float stepY;
    float norm_scale;
    int bump_code;
};
[[vk::binding(0, 0)]] ConstantBuffer<Bump> bump;
[[vk::binding(1, 0)]] Sampler2D<float4> srcMap;

[shader("vertex")]
float4 normgenV(float3 position : POSITION, float2 texcoord0 : TEXCOORD0,
                out float2 vary_texcoord0 : TEXCOORD0) : SV_Position
{
    vary_texcoord0 = texcoord0;
    return float4(position.xy * 2 - 1, -1, 1);
}

float heightAt(float2 uv)
{
    float value = dot(srcMap.Sample(uv).rgb, float3(0.2995, 0.5875, 0.1145));
    return bump.bump_code == 2 ? 1 - value : value;
}

// Keep the cross-product sum separate from normalization. Mesa D3D12
// rounds that sum differently when folded into the normalize expression.
float3 packNormal(float3 sum)
{
    return normalize(sum) * 0.5 + 0.5;
}

[shader("fragment")]
float4 normgenF(float2 vary_texcoord0 : TEXCOORD0) : SV_Target
{
    float2 uv = vary_texcoord0;
    float c = heightAt(uv);
    float2 dx = float2(bump.stepX, 0);
    float2 dy = float2(0, bump.stepY);
    float3 right = float3(bump.norm_scale, 0, (heightAt(uv + dx) - c) * 512);
    float3 left = float3(-bump.norm_scale, 0, (heightAt(uv - dx) - c) * 512);
    float3 up = float3(0, -bump.norm_scale, (heightAt(uv - dy) - c) * 512);
    float3 down = float3(0, bump.norm_scale, (heightAt(uv + dy) - c) * 512);
    float3 n = cross(right, down) + cross(down, left) + cross(left, up) + cross(up, right);
    return float4(packNormal(n), c);
}
