// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file glowF.glsl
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

struct Glow
{
    float2 glowDelta;
    float glowStrength;
    float minLuminance;
    float maxExtractAlpha;
    float3 lumWeights;
    float3 warmthWeights;
    float warmthAmount;
    float2 screen_res;
};
[[vk::binding(0, 0)]] ConstantBuffer<Glow> settings;
[[vk::binding(1, 0)]] Sampler2D<float4> diffuseMap;
[[vk::binding(2, 0)]] Sampler2D<float4> glowNoiseMap;

[shader("vertex")]
float4 glowExtractV(float3 position : POSITION, out float2 vary_texcoord0 : TEXCOORD0) : SV_Position
{
    vary_texcoord0 = position.xy * 0.5 + 0.5;
    return float4(position, 1);
}

[shader("fragment")]
float4 glowExtractF(float2 vary_texcoord0 : TEXCOORD0) : SV_Target
{
    float4 sample = diffuseMap.Sample(vary_texcoord0);
    float low = settings.minLuminance;
    float lum = smoothstep(low, low + 1, dot(sample.rgb, settings.lumWeights));
    float3 tint = sample.rgb * settings.warmthWeights;
    float warmth = smoothstep(low, low + 1, max(tint.r, max(tint.g, tint.b)));
#if HAS_NOISE
    float2 uv = vary_texcoord0 * (settings.screen_res / 128.0);
    sample.rgb = max(sample.rgb + glowNoiseMap.Sample(uv).rgb / 64.0, 0);
#endif
    sample.a = max(sample.a, lerp(lum, warmth, settings.warmthAmount) * settings.maxExtractAlpha);
    return sample;
}

float4 tapPair(float2 uv, float distance)
{
    return float4(uv + settings.glowDelta * distance, uv + settings.glowDelta * (distance + 4));
}

[shader("vertex")]
float4 glowV(float3 position : POSITION, out float4 vary_texcoord0 : TEXCOORD0,
             out float4 vary_texcoord1 : TEXCOORD1, out float4 vary_texcoord2 : TEXCOORD2,
             out float4 vary_texcoord3 : TEXCOORD3) : SV_Position
{
    float2 uv = position.xy * 0.5 + 0.5;
    vary_texcoord0 = tapPair(uv, -3.5);
    vary_texcoord1 = tapPair(uv, -2.5);
    vary_texcoord2 = tapPair(uv, -1.5);
    vary_texcoord3 = tapPair(uv, -0.5);
    return float4(position, 1);
}

[shader("fragment")]
float4 glowF(float4 vary_texcoord0 : TEXCOORD0, float4 vary_texcoord1 : TEXCOORD1,
             float4 vary_texcoord2 : TEXCOORD2, float4 vary_texcoord3 : TEXCOORD3) : SV_Target
{
    float4 col = 0.25 * diffuseMap.Sample(vary_texcoord0.xy);
    col += 0.5 * diffuseMap.Sample(vary_texcoord1.xy);
    col += 0.8 * diffuseMap.Sample(vary_texcoord2.xy);
    col += diffuseMap.Sample(vary_texcoord3.xy);
    col += diffuseMap.Sample(vary_texcoord0.zw);
    col += 0.8 * diffuseMap.Sample(vary_texcoord1.zw);
    col += 0.5 * diffuseMap.Sample(vary_texcoord2.zw);
    col += 0.25 * diffuseMap.Sample(vary_texcoord3.zw);
    return max(float4(col.rgb * settings.glowStrength, col.a), 0);
}
