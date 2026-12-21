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

// Receiver geometry shared by the directional and local filters. Surfaces
// without the scene depth attachment supply their own geometric normal.
float maxSlope() { __intrinsic_asm "(SHADOW_GRAD_MAX)"; }
float normalTexels() { __intrinsic_asm "(SHADOW_NORMAL_OFFSET_TEXELS)"; }

float3 faceNormal(float3 n)
{
    return dot(n, n) > 1.e-8 ? normalize(n) : float3(0, 0, 1);
}

#if !NO_DEPTH
cbuffer Common
{
    float2 screen_res;
};
float4 positionAt(float2 uv) { __intrinsic_asm "getPosition"; }

// Reject depth discontinuities before comparing the two directions with
// the shading normal. The two sides can belong to different surfaces.
float3 axisStep(float3 fwd, float3 bwd, bool vf, bool vb, float3 n, out bool ok)
{
    ok = vf || vb;
    if (!vb) return fwd;
    if (!vf) return bwd;
    float zf = abs(fwd.z), zb = abs(bwd.z);
    float hi = max(zf, zb);
    if (hi - min(zf, zb) > .5 * hi + .002)
        return zf < zb ? fwd : bwd;
    float df = dot(fwd, n), db = dot(bwd, n);
    return df * df * dot(bwd, bwd) < db * db * dot(fwd, fwd) ? fwd : bwd;
}

float3 geometricNormal(float2 uv, float3 p, float3 normal)
{
    __requirePrelude("vec4 getPosition(vec2);");
    float3 n = faceNormal(normal);
    float2 px = 1. / screen_res;
    float tolerance = .03 * abs(p.z) + .02;
    float3 xr = positionAt(uv + float2(px.x, 0)).xyz - p;
    float3 xl = p - positionAt(uv - float2(px.x, 0)).xyz;
    float3 yu = positionAt(uv + float2(0, px.y)).xyz - p;
    float3 yd = p - positionAt(uv - float2(0, px.y)).xyz;
    bool okx, oky;
    float3 x = axisStep(xr, xl, uv.x + px.x < 1. && abs(xr.z) <= tolerance,
                                uv.x - px.x > 0. && abs(xl.z) <= tolerance, n, okx);
    float3 y = axisStep(yu, yd, uv.y + px.y < 1. && abs(yu.z) <= tolerance,
                                uv.y - px.y > 0. && abs(yd.z) <= tolerance, n, oky);
    if (!okx || !oky) return n;
    x *= rsqrt(max(dot(x, x), 1.e-12));
    y *= rsqrt(max(dot(y, y), 1.e-12));
    float3 geometric = cross(x, y);
    float len2 = dot(geometric, geometric);
    if (!(len2 > 1.e-4)) return n;
    geometric *= rsqrt(len2);
    return dot(geometric, p) > 0. ? -geometric : geometric;
}
#endif

float3 shadowRow(float4x4 m, int i)
{
    return float3(m[0][i], m[1][i], m[2][i]);
}

float2 shadowUVScale(float4x4 m)
{
    float3 x = shadowRow(m, 0), y = shadowRow(m, 1);
    return sqrt(float2(dot(x, x), dot(y, y)));
}

float shadowDepthScale(float4x4 m)
{
    return length(shadowRow(m, 2));
}

float shadowTexelMetres(float4x4 m, float2 res)
{
    float2 size = shadowUVScale(m) * res;
    return 1. / max(min(size.x, size.y), 1.e-6);
}

float2 shadowPlaneGradient(float4x4 m, float3 n)
{
    float3 x = shadowRow(m, 0), y = shadowRow(m, 1), z = shadowRow(m, 2);
    float3 np = float3(dot(x, n) / dot(x, x), dot(y, n) / dot(y, y), dot(z, n) / dot(z, z));
    float nz = abs(np.z) < 1.e-7 ? (np.z < 0. ? -1.e-7 : 1.e-7) : np.z;
    return clamp(-np.xy / nz, -maxSlope(), maxSlope());
}

float shadowWorldBias(float metres, float depth, float texels)
{
    return texels * metres * depth;
}

float3 shadowNormalOffsetPos(float3 p, float3 n, float sine, float metres)
{
    return p + n * (normalTexels() * metres * sine);
}

float3 shadowReceiverGeometry(float2 uv, float3 p, float3 inputNormal, float3 light, out float sine)
{
#if NO_DEPTH
    float3 n = faceNormal(inputNormal);
#else
    float3 n = geometricNormal(uv, p, inputNormal);
#endif
    float d = clamp(dot(n, light), 0., 1.);
    sine = sqrt(max(1. - d * d, 0.));
    return n;
}

// Exercise every public symbol of this separately linked GL library.
[shader("fragment")]
float4 checkCommon(float2 uv : TEXCOORD0, float3 p : TEXCOORD1, float3 n : TEXCOORD2,
                   float4x4 m : TEXCOORD3) : SV_Target
{
    float sine;
    float3 normal = shadowReceiverGeometry(uv, p, n, n, sine);
    float texel = shadowTexelMetres(m, uv);
    float3 pos = shadowNormalOffsetPos(p, normal, sine, texel);
    float bias = shadowWorldBias(texel, shadowDepthScale(m), sine);
    return float4(pos, bias) + float4(shadowPlaneGradient(m, n), shadowUVScale(m));
}
