// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file class1/deferred/shadowUtil.glsl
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

// Legacy sampler comparison remains independent of the raw depth reads
// and temporal reconstruction used by the Stochastic method.
#if SUN || SPOT
cbuffer PCF
{
    float4x4 shadow_matrix[6];
#if SUN
    float3 primary_light_dir;
    float primary_shadow_strength;
    float4 shadow_clip;
    float2 shadow_res;
    float shadow_bias;
    float shadow_offset;
#endif
#if SPOT
    float2 proj_shadow_res;
    float spot_shadow_bias;
    float spot_shadow_offset;
    float spot_shadow_reach;
#endif
};
#endif

#if SUN
Sampler2DShadow shadowMap0;
Sampler2DShadow shadowMap1;
Sampler2DShadow shadowMap2;
Sampler2DShadow shadowMap3;

float2 depthGradient(float4x4 m, float3 p, float3 normal, float3 c)
{
    if (dot(normal, normal) < 1.e-8) return 0.;
    float3 n = normalize(normal);
    float3 u = normalize(cross(n, abs(n.x) < .9 ? float3(1, 0, 0) : float3(0, 1, 0)));
    float3 v = cross(n, u);
    float4 a = mul(float4(p + u * .05, 1), m);
    float4 b = mul(float4(p + v * .05, 1), m);
    float3 du = a.xyz / a.w - c;
    float3 dv = b.xyz / b.w - c;
    float det = du.x * dv.y - du.y * dv.x;
    if (abs(det) < 1.e-14) return 1.e4;
    return abs(float2(du.z * dv.y - du.y * dv.z, du.x * dv.z - du.z * dv.x) / det);
}

float pcfSun(Sampler2DShadow cascade, float3 n, float4 p, float2 uv, float4x4 m)
{
    float4 projected = mul(p, m);
    float3 c = projected.xyz / projected.w;
    float2 slope = depthGradient(m, p.xyz, n, c);
    c.z += shadow_bias * 2.;
    float x = c.x;
    c.x = floor(c.x * shadow_res.x + frac(uv.y * shadow_res.y)) / shadow_res.x;
    float2 texel = 1. / shadow_res;
    float2 snap = float2(abs(c.x - x), 0.) + .5 * texel;
    float z = c.z - min(dot(slope, snap), .004);
    float visibility = cascade.SampleCmp(c.xy, z) * 4.;
    float za = c.z - min(dot(slope, snap + float2(1.5, .5) * texel), .004);
    float zb = c.z - min(dot(slope, snap + float2(.5, 1.5) * texel), .004);
    visibility += cascade.SampleCmp(c.xy + float2(1.5, .5) * texel, za);
    visibility += cascade.SampleCmp(c.xy + float2(.5, -1.5) * texel, zb);
    visibility += cascade.SampleCmp(c.xy + float2(-1.5, -.5) * texel, za);
    visibility += cascade.SampleCmp(c.xy + float2(-.5, 1.5) * texel, zb);
    return clamp(visibility * .125, 0., 1.);
}
#endif

float sampleDirectionalShadow(float3 pos, float3 n, float2 uv)
{
#if SUN
    float3 light = normalize(primary_light_dir);
    float d = clamp(max(0., dot(n, light)), 0., 1.);
    float3 offset = light * (1. - d);
    float4 p = float4(pos + offset * shadow_offset * 2., 1.);
    if (!(p.z > -shadow_clip.w)) return 1.;

    float4 first = shadow_clip * -.75;
    float4 last = shadow_clip * -1.25;
    float4 width = first - last;
    float visibility = 0., weight = 0.;
    if (p.z < first.z)
    {
        float w = 1. - max(p.z - last.z, 0.) / width.z;
        visibility += pcfSun(shadowMap3, n, p, uv, shadow_matrix[3]) * w;
        weight += w;
        visibility += max((pos.z + shadow_clip.z) / (shadow_clip.z - shadow_clip.w) * 2. - 1., 0.);
    }
    if (p.z < first.y && p.z > last.z)
    {
        float w = 1. - max(p.z - last.y, 0.) / width.y;
        w -= max(first.z - p.z, 0.) / width.z;
        visibility += pcfSun(shadowMap2, n, p, uv, shadow_matrix[2]) * w;
        weight += w;
    }
    if (p.z < first.x && p.z > last.y)
    {
        float w = 1. - max(p.z - last.x, 0.) / width.x;
        w -= max(first.y - p.z, 0.) / width.y;
        visibility += pcfSun(shadowMap1, n, p, uv, shadow_matrix[1]) * w;
        weight += w;
    }
    if (p.z > last.x)
    {
        float w = 1. - max(first.x - p.z, 0.) / width.x;
        visibility += pcfSun(shadowMap0, n, p, uv, shadow_matrix[0]) * w;
        weight += w;
    }
    return lerp(1., visibility / weight, primary_shadow_strength);
#else
    return 1.;
#endif
}

#if SPOT
Sampler2DShadow shadowMap4;
Sampler2DShadow shadowMap5;

// Finish the five comparisons before weighting their sum. Keep the
// accumulator live across the last addition to match Mesa's PCF rounding.
void addSpotTap(inout float visibility, float tap)
{
    visibility += tap;
}

float pcfSpot(Sampler2DShadow spot, float4 projected, float2 pos)
{
    float3 c = projected.xyz / projected.w;
    c.z += spot_shadow_bias * .8;
    c.x = floor(proj_shadow_res.x * c.x + frac(pos.y * .666666666)) / proj_shadow_res.x;
    float2 off = 1. / proj_shadow_res;
    off.y *= 1.5;
    float visibility = spot.SampleCmp(c.xy, c.z);
    visibility += spot.SampleCmp(c.xy + float2(off.x * 2., off.y), c.z);
    visibility += spot.SampleCmp(c.xy + float2(off.x, -off.y), c.z);
    visibility += spot.SampleCmp(c.xy + float2(-off.x, off.y), c.z);
    addSpotTap(visibility, spot.SampleCmp(c.xy + float2(-off.x * 2., -off.y), c.z));
    return visibility * .2;
}
#endif

float sampleSpotShadow(float3 pos, float3 n, int index, float2 uv)
{
#if SPOT
    float4 p = float4(pos + n * spot_shadow_offset, 1.);
    float reach = spot_shadow_reach > 1. ? spot_shadow_reach : 128.;
    float fade = clamp((reach - length(p.xyz)) / (.2 * reach), 0., 1.);
    if (fade <= 0.) return 1.;
    float visibility;
    if (index == 0) visibility = pcfSpot(shadowMap4, mul(p, shadow_matrix[4]), p.xy);
    else visibility = pcfSpot(shadowMap5, mul(p, shadow_matrix[5]), p.xy);
    return lerp(1., visibility, fade);
#else
    return 1.;
#endif
}

[shader("fragment")]
float2 checkPCF(float3 p : TEXCOORD0, float3 n : TEXCOORD1, float2 uv : TEXCOORD2) : SV_Target
{
    return float2(sampleDirectionalShadow(p, n, uv), sampleSpotShadow(p, n, 0, uv));
}
