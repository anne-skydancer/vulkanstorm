// SPDX-License-Identifier: GPL-3.0-or-later
/**
* @file materialF.glsl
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

cbuffer Material
{
    float emissive_brightness;
    float env_intensity;
    float4 specular_color;
    int classic_mode;
    float3 primary_light_dir;
    float4 light_position[8];
    float3 light_direction[8];
    float4 light_attenuation[8];
    float3 light_diffuse[8];
};

Sampler2D<float4> diffuseMap, bumpMap, specularMap, lightFunc;

void clipMirror(float3 p) { __intrinsic_asm "mirrorClip"; }
void clipWater(float3 p) { __intrinsic_asm "waterClip"; }
float3 toLinear(float3 c) { __intrinsic_asm "srgb_to_linear"; }
float3 toSRGB(float3 c) { __intrinsic_asm "linear_to_srgb"; }
int coverage(float a) { __intrinsic_asm "alpha_stochastic_mask"; }
float directional(float3 p, float3 n, float2 uv) { __intrinsic_asm "sampleDirectionalShadow"; }
float diffuseSun(float da, float shadow) { __intrinsic_asm "sunShadowedDiffuse"; }
void atmosphere(float3 p, float3 n, float3 light, out float3 direct, out float3 ambient,
                out float3 atten, out float3 additive) { __intrinsic_asm "calcAtmosphericVarsLinear"; }
float4 fog(float3 p, float3 additive, float3 atten, float4 c) { __intrinsic_asm "applySkyAndWaterFog"; }
void halfVectors(float3 light, float3 n, float3 v, out float3 h, out float3 l,
                 out float nh, out float nl, out float nv, out float vh, out float distance)
{
    __intrinsic_asm "calcHalfVectors";
}
void probes(inout float3 ambient, inout float3 gloss, inout float3 legacy, float2 uv, float3 p,
            float3 n, float roughness, float env, bool transparent, float3 sky)
{
    __intrinsic_asm "sampleReflectionProbesLegacy";
}
void reflectGloss(inout float3 c, float3 gloss, float4 spec, float3 p, float3 n)
{
    __intrinsic_asm "applyGlossEnv";
}
void reflectLegacy(inout float3 c, float3 legacy, float4 spec, float3 p, float3 n, float env)
{
    __intrinsic_asm "applyLegacyEnv";
}

// This is the viewer's legacy material model. Preserve its distance
// conversion, spot falloff, seven lights and two-step glare accumulation.
float3 localLight(int i, float3 p, float3 v, float3 n, float3 base, float4 spec, inout float glare)
{
    float falloff = light_attenuation[i].y;
    float radius = (12. * falloff - 9.) / light_attenuation[i].x;
    float3 l = light_position[i].xyz - p;
    float distance = length(l) / radius;
    float3 colour = 0.;
    if (distance > 0. && radius > 0.)
    {
        l = normalize(l);
        float attenuation = saturate(1. - (distance - (1. - falloff)) / falloff);
        attenuation *= attenuation;
        attenuation *= 2.;
        if (attenuation <= 0.) return colour;
        float spot = max(dot(-light_direction[i], l), light_attenuation[i].z);
        float da = spot * spot * dot(n, l);
        float lit = 0.;
        if (da >= 0.)
        {
            lit = saturate(da * attenuation);
            colour = lit * light_diffuse[i] * base;
        }
        if (spec.a > 0.)
        {
            float3 h = normalize(l + v);
            float nh = dot(n, h);
            float nv = dot(n, v);
            float vh = dot(v, h);
            float fresnel = pow(1. - dot(h, v), 5.) * .4 + .5;
            float denom = 2. * nh;
            float gt = max(0., min(denom * nv / vh, denom * da / vh));
            if (nh > 0.)
            {
                float lookup = lightFunc.Sample(float2(nh, spec.a)).r;
                float scale = fresnel * lookup * gt / (nh * da);
                float3 highlight = saturate(lit * scale * light_diffuse[i] * spec.rgb);
                colour += highlight;
                float peak = max(max(highlight.r, highlight.g), highlight.b);
                glare = max(glare, highlight.r);
                glare += max(peak, 0.);
            }
        }
    }
    return max(colour * (classic_mode > 0 ? .9 : 1.), 0.);
}

float3 localLights(float3 p, float3 n, float3 base, float4 spec, inout float glare)
{
    float3 v = normalize(-p);
    float3 sum = 0.;
    [ForceUnroll]
    for (int i = 1; i < 8; ++i)
    {
        sum += localLight(i, p, v, n, base, spec, glare);
    }
    return sum;
}

float reflectedGlare(float3 legacy, float env)
{
    return saturate(max(max(legacy.r, legacy.g), legacy.b)) * env;
}

float opacity(float alpha, float glare, float tint)
{
    glare *= 1. - emissive_brightness;
    return max(alpha, min(glare, 1.)) * tint;
}

#ifdef ALPHA_STOCHASTIC
float4 maskResult(float alpha, out uint mask)
{
    __requirePrelude("int alpha_stochastic_mask(float);");
    mask = uint(coverage(alpha));
    return float4(0., 0., 0., max(alpha, 0.));
}
#endif

[shader("fragment")]
float4 materialF(centroid float3 vary_position : TEXCOORD0,
                 centroid float3 vary_normal : TEXCOORD1,
                 centroid float2 vary_texcoord0 : TEXCOORD2,
#ifdef HAS_NORMAL_MAP
                 centroid float3 vary_tangent : TEXCOORD3, nointerpolation float vary_sign : TEXCOORD4,
                 centroid float2 vary_texcoord1 : TEXCOORD5,
#endif
#ifdef HAS_SPECULAR_MAP
                 centroid float2 vary_texcoord2 : TEXCOORD6,
#endif
#ifdef ALPHA_STOCHASTIC
                 out uint mask : SV_Coverage,
#endif
                 centroid float4 vertex_color : COLOR) : SV_Target
{
    __requirePrelude("void mirrorClip(vec3);");
    __requirePrelude("void waterClip(vec3);");
    __requirePrelude("vec3 srgb_to_linear(vec3);");
    __requirePrelude("void sampleReflectionProbesLegacy(inout vec3, inout vec3, inout vec3, vec2, vec3, vec3, float, float, bool, vec3);");
    float3 p = vary_position;
    clipMirror(p);
    clipWater(p);
    float4 base = diffuseMap.Sample(vary_texcoord0);
    base.rgb *= vertex_color.rgb;
#ifdef ALPHA_STOCHASTIC
    // Keep this test ahead of all optional texture loads. The draw pool
    // intentionally skips binding normal/specular maps for matte materials.
    if ((env_intensity <= 0. && specular_color.a <= 0.) || base.a >= 1. || emissive_brightness >= 1.)
        return maskResult(base.a * vertex_color.a, mask);
#endif
#ifdef HAS_SPECULAR_MAP
    float4 spec = specularMap.Sample(vary_texcoord2);
    spec.rgb *= specular_color.rgb;
#else
    float4 spec = float4(specular_color.rgb, 1.);
#endif
    float env = env_intensity * spec.a;
    float gloss = specular_color.a;
#ifdef HAS_NORMAL_MAP
    float4 bump = bumpMap.Sample(vary_texcoord1);
    gloss *= bump.a;
    float3 texel = bump.xyz * 2. - 1.;
    float3 b = vary_sign * cross(vary_normal, vary_tangent);
    float3 n = normalize(texel.x * vary_tangent + texel.y * b + texel.z * vary_normal);
#else
    float3 n = normalize(vary_normal);
#endif
    spec.rgb = toLinear(spec.rgb);
    spec.a = gloss;
    float glare = 0.;
    float3 glossy = 0., legacy = 0.;
#ifdef ALPHA_STOCHASTIC
    // The branch must be uniform even when the specular map masks a reflection
    // on only one side of the quad. The fallback cube uses implicit LOD.
    if (env_intensity > 0.)
    {
        float3 ambient = 0.;
        probes(ambient, glossy, legacy, p.xy * .5 + .5, p, n, gloss, env, true, float3(0.));
        glare += reflectedGlare(legacy, env);
    }
    if (gloss > 0.) localLights(p, n, float3(0.), spec, glare);
    return maskResult(opacity(base.a, glare, vertex_color.a), mask);
#else
    __requirePrelude("vec3 linear_to_srgb(vec3);");
    __requirePrelude("float sunShadowedDiffuse(float, float);");
    __requirePrelude("void calcAtmosphericVarsLinear(vec3, vec3, vec3, out vec3, out vec3, out vec3, out vec3);");
    __requirePrelude("vec4 applySkyAndWaterFog(vec3, vec3, vec3, vec4);");
    __requirePrelude("void calcHalfVectors(vec3, vec3, vec3, out vec3, out vec3, out float, out float, out float, out float, out float);");
    __requirePrelude("void applyGlossEnv(inout vec3, vec3, vec4, vec3, vec3);");
    __requirePrelude("void applyLegacyEnv(inout vec3, vec3, vec4, vec3, vec3, float);");
    float3 diffuse = toLinear(base.rgb);
    float shadow = 1.;
#ifdef HAS_SUN_SHADOW
    __requirePrelude("float sampleDirectionalShadow(vec3, vec3, vec2);");
    shadow = directional(p, n, vary_texcoord0);
#endif
    float3 sun, sky, additive, atten;
    atmosphere(p, n, primary_light_dir, sun, sky, additive, atten);
    if (classic_mode > 0) sun *= 1.35;
    float3 colour = sky;
    probes(colour, glossy, legacy, p.xy * .5 + .5, p, n, gloss, env, true, sky);
    float da = saturate(dot(n, primary_light_dir));
    if (classic_mode > 0)
    {
        da = pow(da, 1.2);
        float3 direct = float3(diffuseSun(da, shadow));
        colour = toLinear(colour * .9 + toSRGB(direct) * sun * .7);
        sun = toLinear(sun);
    }
    else
    {
        colour += diffuseSun(da, shadow) * sun;
    }
    colour *= diffuse;
    if (gloss > 0.)
    {
        float3 h, l;
        float nh, nl, nv, vh, distance;
        halfVectors(primary_light_dir, n, -normalize(p), h, l, nh, nl, nv, vh, distance);
        if (nl > 0. && nh > 0.)
        {
            float lit = min(nl * 6., 1.);
            float fresnel = pow(1. - vh, 5.) * .4 + .5;
            float denom = 2. * nh;
            float gt = max(0., min(denom * nv / vh, denom * nl / vh));
            float scale = shadow * fresnel * lightFunc.Sample(float2(nh, gloss)).r * gt / (nh * nl);
            colour += lit * scale * sun * spec.rgb;
        }
        reflectGloss(colour, glossy, spec, p, n);
    }
    colour = lerp(colour, diffuse, emissive_brightness);
    if (env > 0.)
    {
        reflectLegacy(colour, legacy, spec, p, n, env);
        glare += reflectedGlare(legacy, env);
    }
    colour += localLights(p, n, diffuse, spec, glare);
    colour = fog(p, additive, atten, float4(colour, 1.)).xyz;
    float alpha = opacity(base.a, glare, vertex_color.a);
    return max(float4(colour * (classic_mode > 0 ? 1.1 : 1.), alpha), 0.);
#endif
}
