// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file class1\deferred\terrainF.glsl
 *
 * $LicenseInfo:firstyear=2023&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2023, Linden Research, Inc.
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

// Each layer owns its own four texture slots. Specialization removes
// absent channels before assigning named sampler uniforms.
struct Layer
{
    Sampler2D<float4> base_color;
#if DETAIL >= -3
    Sampler2D<float4> metallic_roughness;
#endif
#if DETAIL >= -2
    Sampler2D<float4> normal;
#endif
#if DETAIL >= 0
    Sampler2D<float4> emissive;
#endif
};
Layer detail_0, detail_1, detail_2, detail_3;
#ifdef PAINT
Sampler2D<float4> paint_map;
#else
Sampler2D<float4> alpha_ramp;
#endif
cbuffer Terrain
{
    float4 baseColorFactors[4];
    float4 minimum_alphas;
#if DETAIL >= -3
    float4 metallicFactors, roughnessFactors;
#endif
#if DETAIL >= 0
    float3 emissiveColors[4];
#endif
};

float4 ramp(float3 a) { __intrinsic_asm "terrainRamp"; }
float4 paint(float3 a) { __intrinsic_asm "terrainPaint"; }
float threshold(float4 w, float4 v) { __intrinsic_asm "terrainThreshold"; }
float3 axes(float3 n) { __intrinsic_asm "terrainAxes"; }

struct Values
{
    float4 base;
#if DETAIL >= -3
    float3 orm;
#endif
#if DETAIL >= -2
    float3 tangent;
#endif
#if DETAIL >= 0
    float3 emissive;
#endif
};

Values readLayer(Layer layer, float2 uv)
{
    Values result;
    result.base = layer.base_color.Sample(uv);
    result.base.rgb = toLinear(result.base.rgb);
#if DETAIL >= -3
    result.orm = layer.metallic_roughness.Sample(uv).rgb;
#endif
#if DETAIL >= -2
    result.tangent = layer.normal.Sample(uv).xyz * 2. - 1.;
#endif
#if DETAIL >= 0
    result.emissive = toLinear(layer.emissive.Sample(uv).rgb);
#endif
    return result;
}

Values accumulate(Values total, Values layer, float w)
{
    total.base += layer.base * w;
#if DETAIL >= -3
    total.orm += layer.orm * w;
#endif
#if DETAIL >= -2
    total.tangent += layer.tangent * w;
#endif
#if DETAIL >= 0
    total.emissive += layer.emissive * w;
#endif
    return total;
}

struct Frame
{
    float3 n;
    bool front;
#if DETAIL >= -2
    float3 tangents[4];
    float signs[4];
#endif
#ifdef TRI
    float4 coords[10];
    float3 signedAxis;
    float3 weight;
#else
    float4 coords[2];
#endif
};

float2 coordinates(Frame f, int index)
{
    float4 packed = f.coords[index / 2];
    return index % 2 == 0 ? packed.xy : packed.zw;
}

#ifdef TRI
float2 flip(float2 uv, float2 other, float direction)
{
    return lerp(other, uv, max(0., direction));
}

float3 orient(float3 normal, float direction)
{
    float s = 2. * direction + 1.;
    s /= abs(s);
    normal.xy = min(0., s) * normal.xy + min(0., -s) * -normal.xy;
    return normal;
}

Values projectLayer(Layer layer, Frame f, int i)
{
    Values value = (Values)0;
    int start = i * 5;
    if (f.weight.x > 0.)
    {
        float2 uv = flip(coordinates(f, start + 1), coordinates(f, start + 3), f.signedAxis.x);
        Values v = readLayer(layer, uv);
#if DETAIL >= -2
        v.tangent = orient(v.tangent, f.signedAxis.x);
        v.tangent.xy = float2(-v.tangent.y, v.tangent.x) * f.signs[i];
#endif
        value = accumulate(value, v, f.weight.x);
    }
    if (f.weight.y > 0.)
    {
        float2 uv = flip(coordinates(f, start + 2), coordinates(f, start + 4), f.signedAxis.y);
        Values v = readLayer(layer, uv);
#if DETAIL >= -2
        v.tangent = orient(v.tangent, f.signedAxis.y);
        v.tangent.xy = -v.tangent.xy;
#endif
        value = accumulate(value, v, f.weight.y);
    }
    if (f.weight.z > 0.)
    {
        float2 uv = flip(coordinates(f, start), float2(0.), f.signedAxis.z);
        Values v = readLayer(layer, uv);
#if DETAIL >= -2
        v.tangent = orient(v.tangent, f.signedAxis.z);
#endif
        value = accumulate(value, v, f.weight.z);
    }
    return value;
}
#endif

Values material(Layer layer, Frame f, int i)
{
#ifdef TRI
    Values v = projectLayer(layer, f, i);
#else
    Values v = readLayer(layer, coordinates(f, i));
#endif
    v.base *= baseColorFactors[i];
#if DETAIL >= -3
    v.orm *= float3(1., roughnessFactors[i], metallicFactors[i]);
#endif
#if DETAIL >= -2
    v.tangent = tangentNormal(v.tangent, f.n, f.tangents[i], f.signs[i], f.front);
#endif
#if DETAIL >= 0
    v.emissive *= emissiveColors[i];
#endif
    return v;
}

[shader("fragment")]
Surface pbrterrainF(float3 vary_position : TEXCOORD0, float3 vary_normal : TEXCOORD1,
#ifdef PAINT
                    float2 vary_texcoord : TEXCOORD2,
#else
                    float4 vary_texcoord0 : TEXCOORD2, float4 vary_texcoord1 : TEXCOORD3,
#endif
#if DETAIL >= -2
                    float3 vary_tangents[4] : TEXCOORD4, nointerpolation float vary_signs[4] : TEXCOORD8,
#endif
#ifdef TRI
                    float3 vary_vertex_normal : TEXCOORD12, float4 vary_coords[10] : TEXCOORD13,
#else
                    float4 vary_coords[2] : TEXCOORD13,
#endif
                    bool front : SV_IsFrontFace)
{
    surfaceInterface();
    __requirePrelude("float terrainThreshold(vec4, vec4);");
    __requirePrelude("vec3 srgb_to_linear(vec3);");
    mirror(vary_position);
    Frame f;
    f.front = front;
    f.n = vary_normal;
    f.coords = vary_coords;
#if DETAIL >= -2
    f.tangents = vary_tangents;
    f.signs = vary_signs;
#endif
#ifdef TRI
    __requirePrelude("vec3 terrainAxes(vec3);");
    f.signedAxis = sign(vary_vertex_normal);
    f.weight = axes(vary_vertex_normal);
#endif
#ifdef PAINT
    __requirePrelude("vec4 terrainPaint(vec3);");
    float4 w = paint(paint_map.Sample(vary_texcoord).xyz);
#else
    __requirePrelude("vec4 terrainRamp(vec3);");
    float4 w = ramp(float3(alpha_ramp.Sample(vary_texcoord0.zw).a,
                           alpha_ramp.Sample(vary_texcoord1.xy).a,
                           alpha_ramp.Sample(vary_texcoord1.zw).a));
#endif
    Values v = (Values)0;
    if (w.x > 0.) v = accumulate(v, material(detail_0, f, 0), w.x);
    if (w.y > 0.) v = accumulate(v, material(detail_1, f, 1), w.y);
    if (w.z > 0.) v = accumulate(v, material(detail_2, f, 2), w.z);
    if (w.w > 0.) v = accumulate(v, material(detail_3, f, 3), w.w);
    if (v.base.a < threshold(w, minimum_alphas)) discard;
    // The existing G-buffer stores the weighted blue factor in this lane.
    float factor = threshold(w, float4(baseColorFactors[0].z, baseColorFactors[1].z,
                                       baseColorFactors[2].z, baseColorFactors[3].z));
#if DETAIL >= -2
    float3 normal = normalize(v.tangent);
#else
    float3 normal = vary_normal;
#endif
    normal *= front ? 1. : -1.;
#if DETAIL >= -1
    float3 orm = v.orm;
#elif DETAIL >= -3
    float3 orm = float3(1., v.orm.gb);
#else
    float3 orm = float3(1., 1., 0.);
#endif
    Surface result;
    result.albedo = max(float4(v.base.xyz, 0.), 0.);
    result.material = max(float4(orm, factor), 0.);
    result.normal = encode(normal, 0., pbrFlag());
#if DETAIL >= 0
    result.emissive = max(float4(v.emissive, 0.), 0.);
#else
    result.emissive = 0.;
#endif
    return result;
}
