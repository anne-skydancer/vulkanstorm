// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file pbrmetallicroughnessF.glsl
 *
 * $LicenseInfo:firstyear=2024&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2022, Linden Research, Inc.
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

// Native glTF metallic/roughness meshes use the same material UBO in the
// vertex and fragment stages. The viewer supplies its hardware-sized limit.
cbuffer GLTFMaterials
{
    float4 gltf_material_data[1024];
};
cbuffer Fragment
{
    int gltf_material_id;
#if defined(ALPHA_BLEND) && !defined(UNLIT) && !defined(ALPHA_STOCHASTIC)
    float4 light_position[8];
    float3 light_direction[8];
    float4 light_attenuation[8];
    float3 light_diffuse[8];
    float2 light_deferred_attenuation[8];
    int classic_mode;
    float3 primary_light_dir;
#endif
};
int materialSlots() { __intrinsic_asm "(MAX_UBO_VEC4S)"; }

Sampler2D<float4> diffuseMap, emissiveMap;
Sampler2D<float4> normalMap, metallicRoughnessMap, occlusionMap;

int coverage(float a) { __intrinsic_asm "alpha_stochastic_mask"; }
void atmosphere(float3 p, float3 n, float3 light, out float3 direct, out float3 ambient,
                out float3 atten, out float3 additive) { __intrinsic_asm "calcAtmosphericVarsLinear"; }
float4 fog(float3 p, float3 additive, float3 atten, float4 c) { __intrinsic_asm "applySkyAndWaterFog"; }
float sunShadow(float3 p, float3 n, float2 uv) { __intrinsic_asm "sampleDirectionalShadow"; }
void probes(inout float3 diffuse, inout float3 gloss, float2 uv, float3 p, float3 n, float smooth,
            bool transparent, float3 ambient) { __intrinsic_asm "sampleReflectionProbes"; }
void colours(float3 base, float metal, inout float3 diff, inout float3 spec)
{
    __intrinsic_asm "calcDiffuseSpecular";
}
float3 baseLight(float3 diff, float3 spec, float metal, float3 v, float3 n, float roughness,
                 float3 light, float3 sun, float shadow, float3 radiance, float3 irradiance,
                 float3 emissive, float ao, float3 additive, float3 atten)
{
    __intrinsic_asm "pbrBaseLight";
}
float3 pointLight(float3 diff, float3 spec, float roughness, float metallic, float3 n, float3 p,
                  float3 v, float3 lp, float3 ld, float3 colour, float size, float falloff,
                  float point, float ambiance) { __intrinsic_asm "pbrCalcPointLightOrSpotLight"; }

#ifdef ALPHA_BLEND
#define LOCATION centroid
#else
#define LOCATION
#endif
#if defined(ALPHA_BLEND) || defined(UNLIT)
#define Result float4
#define TARGET : SV_Target
#else
#define Result Surface
#define TARGET
#endif

[shader("fragment")]
Result pbrmetallicroughnessF(
#ifndef UNLIT
    LOCATION float2 normal_uv : TEXCOORD0, LOCATION float2 metallic_roughness_uv : TEXCOORD1,
    LOCATION float2 occlusion_uv : TEXCOORD2, LOCATION float3 vary_tangent : TEXCOORD3,
    nointerpolation float vary_sign : TEXCOORD4, LOCATION float3 vary_normal : TEXCOORD5,
#endif
#ifdef ALPHA_BLEND
    centroid float3 vary_fragcoord : TEXCOORD6,
#endif
    LOCATION float2 base_color_uv : TEXCOORD7, LOCATION float2 emissive_uv : TEXCOORD8,
    LOCATION float4 vertex_color : COLOR, LOCATION float3 vary_position : TEXCOORD9,
#ifdef ALPHA_STOCHASTIC
    out uint mask : SV_Coverage,
#endif
    bool front : SV_IsFrontFace) TARGET
{
    surfaceInterface();
    __requirePrelude("vec3 srgb_to_linear(vec3);");
    float3 emissive = 0.;
    float roughnessFactor = 1., metallicFactor = 1., minimum = -1.;
    if (gltf_material_id > -1)
    {
        int first = min(gltf_material_id, materialSlots() / 12 - 1) * 12;
        emissive = gltf_material_data[first + 10].rgb;
        float4 factors = gltf_material_data[first + 11];
        roughnessFactor = factors.g;
        metallicFactor = factors.b;
        minimum -= factors.a;
    }
    float3 p = vary_position;
    mirror(p);
    float4 base = diffuseMap.Sample(base_color_uv);
    base.rgb = toLinear(base.rgb);
    base *= vertex_color;
    if (base.a < minimum) discard;
#ifdef ALPHA_STOCHASTIC
    __requirePrelude("int alpha_stochastic_mask(float);");
#ifdef UNLIT
    float opacity = base.a;
#else
    float opacity = base.a * vertex_color.a;
#endif
    mask = uint(coverage(opacity));
    return float4(0., 0., 0., max(opacity, 0.));
#else
    emissive *= toLinear(emissiveMap.Sample(emissive_uv).rgb);
#ifdef UNLIT
    return float4(base.rgb + emissive, base.a);
#else
    float3 n = tangentNormal(normalMap.Sample(normal_uv).xyz * 2. - 1., vary_normal,
                             vary_tangent, vary_sign, front);
    float3 orm = metallicRoughnessMap.Sample(metallic_roughness_uv).rgb;
    orm.r = occlusionMap.Sample(occlusion_uv).r;
    orm.g *= roughnessFactor;
    orm.b *= metallicFactor;
#ifndef ALPHA_BLEND
    Surface result;
    result.albedo = max(float4(base.rgb, 0.), 0.);
    result.material = max(float4(orm, 0.), 0.);
    result.normal = encode(n, 0., pbrFlag());
    result.emissive = max(float4(emissive, 0.), 0.);
    return result;
#else
    __requirePrelude("void calcAtmosphericVarsLinear(vec3, vec3, vec3, out vec3, out vec3, out vec3, out vec3);");
    __requirePrelude("vec4 applySkyAndWaterFog(vec3, vec3, vec3, vec4);");
    __requirePrelude("void sampleReflectionProbes(inout vec3, inout vec3, vec2, vec3, vec3, float, bool, vec3);");
    __requirePrelude("void calcDiffuseSpecular(vec3, float, inout vec3, inout vec3);");
    __requirePrelude("vec3 pbrBaseLight(vec3, vec3, float, vec3, vec3, float, vec3, vec3, float, vec3, vec3, vec3, float, vec3, vec3);");
    __requirePrelude("vec3 pbrCalcPointLightOrSpotLight(vec3, vec3, float, float, vec3, vec3, vec3, vec3, vec3, vec3, float, float, float, float);");
    float3 sun, ambient, additive, atten;
    atmosphere(p, n, primary_light_dir, sun, ambient, additive, atten);
    if (classic_mode > 0) sun *= 1.35;
    float shadow = 1.;
#ifdef HAS_SUN_SHADOW
    __requirePrelude("float sampleDirectionalShadow(vec3, vec3, vec2);");
    shadow = sunShadow(p, n, vary_fragcoord.xy / vary_fragcoord.z * .5 + .5);
#endif
    // Keep the blended native glTF path's existing second factor and
    // vertex-alpha applications in both the beauty and opacity passes.
    float roughness = orm.g * roughnessFactor;
    float metallic = orm.b * metallicFactor;
    float3 irradiance = 0., radiance = 0.;
    probes(irradiance, radiance, p.xy * .5 + .5, p, n, 1. - roughness, true, ambient);
    float3 diff = 0., spec = 0.;
    colours(base.rgb, metallic, diff, spec);
    float3 v = -normalize(p);
    float3 colour = baseLight(diff, spec, metallic, v, n, roughness, primary_light_dir, sun, shadow,
                              radiance, irradiance, emissive, orm.r, additive, atten);
    float3 lamps = 0.;
    [ForceUnroll]
    for (int i = 1; i < 8; ++i)
    {
        lamps += pointLight(diff, spec, roughness, metallic, n, p, v, light_position[i].xyz,
                            light_direction[i], light_diffuse[i], light_deferred_attenuation[i].x,
                            light_deferred_attenuation[i].y, light_attenuation[i].z, light_attenuation[i].w);
    }
    colour = fog(p, additive, atten, float4(colour + lamps, 1.)).xyz;
    return max(float4(colour * (classic_mode > 0 ? 1.1 : 1.), base.a * vertex_color.a), 0.);
#endif
#endif
#endif
}
