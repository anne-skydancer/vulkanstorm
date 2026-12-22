// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file softenLightF.glsl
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
 * @file class3/deferred/softenLightF.glsl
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

#define SOFTEN 1
#include "gbuffer.slang"

struct LightingVertex
{
    float4 clip : SV_Position;
    float2 vary_fragcoord : TEXCOORD0;
};

void attenuation(float3 v) { __intrinsic_asm "setAtmosAttenuation"; }
void additiveColour(float3 v) { __intrinsic_asm "setAdditiveColor"; }

[shader("vertex")]
LightingVertex softenVertex(float3 position : POSITION)
{
    __requirePrelude("void setAtmosAttenuation(vec3);");
    __requirePrelude("void setAdditiveColor(vec3);");
    LightingVertex v;
    v.clip = float4(position, 1.);
    attenuation(float3(1));
    additiveColour(float3(0));
    v.vary_fragcoord = v.clip.xy * .5 + .5;
    return v;
}

Sampler2D<float4> lightFunc;
#if SUN || SSAO
Sampler2D<float4> lightMap;
#endif
cbuffer Soften
{
    float3 primary_light_dir;
    int classic_mode;
    float sky_hdr_scale;
#if SSAO
    float ssao_irradiance_scale;
    float ssao_irradiance_max;
    float3x3 ssao_effect_mat;
#endif
};

float sceneDepth(float2 uv) { __intrinsic_asm "getDepth"; }
float4 viewPosition(float2 uv, float depth) { __intrinsic_asm "getPositionWithDepth"; }
GBufferInfo surface(float2 uv) { __intrinsic_asm "getGBuffer"; }
float3 toLinear(float3 c) { __intrinsic_asm "srgb_to_linear"; }
float3 toSrgb(float3 c) { __intrinsic_asm "linear_to_srgb"; }
float3 limitHDR(float3 c) { __intrinsic_asm "clampHDRRange"; }
float diffuseShadow(float da, float shadow) { __intrinsic_asm "sunShadowedDiffuse"; }
bool pbr(float f) { __intrinsic_asm "GET_GBUFFER_FLAG($0, GBUFFER_FLAG_HAS_PBR)"; }
bool hdri(float f) { __intrinsic_asm "GET_GBUFFER_FLAG($0, GBUFFER_FLAG_HAS_HDRI)"; }
bool unlit(float f) { __intrinsic_asm "GET_GBUFFER_FLAG($0, GBUFFER_FLAG_SKIP_ATMOS)"; }
void atmosphere(float3 p, float3 n, float3 light, out float3 direct, out float3 ambient,
                out float3 atten, out float3 additive) { __intrinsic_asm "calcAtmosphericVarsLinear"; }
void probes(inout float3 diffuse, inout float3 gloss, float2 uv, float3 p, float3 n, float smooth,
            bool transparent, float3 ambient) { __intrinsic_asm "sampleReflectionProbes"; }
void legacyProbes(inout float3 diffuse, inout float3 gloss, inout float3 env, float2 uv, float3 p,
                  float3 n, float smooth, float strength, bool transparent, float3 ambient)
{
    __intrinsic_asm "sampleReflectionProbesLegacy";
}
void glossEnv(inout float3 c, float3 gloss, float4 spec, float3 p, float3 n)
{
    __intrinsic_asm "applyGlossEnv";
}
void legacyEnv(inout float3 c, float3 env, float4 spec, float3 p, float3 n, float strength)
{
    __intrinsic_asm "applyLegacyEnv";
}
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
void halfVectors(float3 lv, float3 n, float3 v, out float3 h, out float3 l,
                 out float nh, out float nl, out float nv, out float vh, out float dist)
{
    __intrinsic_asm "calcHalfVectors";
}

float3 adjustIrradiance(float3 irradiance, float ao)
{
#if SSAO
    float3 scaled = min(irradiance * ssao_irradiance_scale, ssao_irradiance_max);
    return lerp(mul(scaled, ssao_effect_mat), irradiance, ao);
#else
    return irradiance;
#endif
}

[shader("fragment")]
float4 softenFragment(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    __requirePrelude("float getDepth(vec2);");
    __requirePrelude("vec4 getPositionWithDepth(vec2, float);");
    __requirePrelude("GBufferInfo getGBuffer(vec2);");
    __requirePrelude("vec3 srgb_to_linear(vec3);");
    __requirePrelude("vec3 linear_to_srgb(vec3);");
    __requirePrelude("vec3 clampHDRRange(vec3);");
    __requirePrelude("float sunShadowedDiffuse(float, float);");
    __requirePrelude("void calcAtmosphericVarsLinear(vec3, vec3, vec3, out vec3, out vec3, out vec3, out vec3);");
    __requirePrelude("void sampleReflectionProbes(inout vec3, inout vec3, vec2, vec3, vec3, float, bool, vec3);");
    __requirePrelude("void sampleReflectionProbesLegacy(inout vec3, inout vec3, inout vec3, vec2, vec3, vec3, float, float, bool, vec3);");
    __requirePrelude("void applyGlossEnv(inout vec3, vec3, vec4, vec3, vec3);");
    __requirePrelude("void applyLegacyEnv(inout vec3, vec3, vec4, vec3, vec3, float);");
    __requirePrelude("void calcDiffuseSpecular(vec3, float, inout vec3, inout vec3);");
    __requirePrelude("vec3 pbrBaseLight(vec3, vec3, float, vec3, vec3, float, vec3, vec3, float, vec3, vec3, vec3, float, vec3, vec3);");
    __requirePrelude("void calcHalfVectors(vec3, vec3, vec3, out vec3, out vec3, out float, out float, out float, out float, out float);");

    float2 uv = vary_fragcoord;
    float3 p = viewPosition(uv, sceneDepth(uv)).xyz;
    GBufferInfo gb = surface(uv);
    float4 base = gb.albedo;
    float4 spec = gb.specular;
    float3 n = gb.normal;
    float3 light = primary_light_dir;
    float shadow = 1., ao = 1.;
#if SUN || SSAO
    float2 visibility = lightMap.Sample(uv).rg;
#if SUN
    shadow = max(visibility.r, base.a);
#endif
#if SSAO
    ao = visibility.g;
#endif
#endif
    float3 sun, ambient, additive, atten;
    atmosphere(p, n, light, sun, ambient, additive, atten);
    if (classic_mode > 0) sun *= 1.35;
    float3 colour;
    if (pbr(gb.gbufferFlag))
    {
        float3 irradiance = ambient, radiance = 0.;
        probes(irradiance, radiance, uv, p, n, 1. - spec.g, false, ambient);
        irradiance = adjustIrradiance(irradiance, ao);
        float3 diff = 0., reflectance = 0.;
        colours(base.rgb, spec.b, diff, reflectance);
        colour = baseLight(diff, reflectance, spec.b, -normalize(p), n, spec.g, light, sun, shadow,
                           radiance, irradiance, gb.emissive.rgb, spec.r, additive, atten);
    }
    else if (hdri(gb.gbufferFlag))
    {
        colour = gb.emissive.rgb;
    }
    else if (unlit(gb.gbufferFlag))
    {
#if EMISSIVE
        colour = toLinear(gb.emissive.rgb) * sky_hdr_scale;
#else
        colour = toLinear(base.rgb) * sky_hdr_scale;
#endif
    }
    else
    {
        base.rgb = toLinear(base.rgb);
        spec.rgb = toLinear(spec.rgb);
        float da = clamp(dot(n, light), 0., 1.);
        float3 irradiance = ambient, gloss = 0., environment = 0.;
        legacyProbes(irradiance, gloss, environment, uv, p, n, spec.a, gb.envIntensity, false, ambient);
        colour = adjustIrradiance(irradiance, ao);
        if (classic_mode > 0)
        {
            float3 direct = diffuseShadow(pow(da, 1.2), shadow);
            colour = toLinear(colour * .9 + (toSrgb(direct) * sun * .7));
            sun = toLinear(sun);
        }
        else
        {
            colour += diffuseShadow(da, shadow) * sun;
        }
        colour *= base.rgb;
        if (spec.a > 0.)
        {
            float3 h, l;
            float nh, nl, nv, vh, dist;
            halfVectors(light, n, -normalize(p), h, l, nh, nl, nv, vh, dist);
            if (nl > 0. && nh > 0.)
            {
                float lit = min(nl * 6., 1.);
                float fresnel = pow(1. - vh, 5.) * .4 + .5;
                float gt = max(0., min(2. * nh * nv / vh, 2. * nh * nl / vh));
                shadow *= fresnel * lightFunc.Sample(float2(nh, spec.a)).r * gt / (nh * nl);
                colour += lit * shadow * sun * spec.rgb;
            }
            glossEnv(colour, gloss, spec, p, n);
        }
        colour = lerp(colour, base.rgb, base.a);
        if (gb.envIntensity > 0.) legacyEnv(colour, environment, spec, p, n, gb.envIntensity);
    }
    return float4(limitHDR(colour * (classic_mode > 0 ? 1.1 : 1.)), 0.);
}
