// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file class1/deferred/deferredUtil.glsl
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
/*  Parts of this file are taken from Sascha Willem's Vulkan GLTF refernce implementation
MIT License

Copyright (c) 2018 Sascha Willems

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/

// Shared BRDF and reconstruction library. The viewer links the individual
// functions into direct, indirect, water, alpha and probe programs.
Sampler2D<float4> normalMap, projectionMap, brdfLut;
Sampler2D<float> depthMap;
cbuffer Deferred
{
    float4x4 inv_proj, proj_mat;
    float2 screen_res;
    float3 proj_n;
    float proj_focus, proj_lod, proj_range, proj_ambiance;
    int classic_mode;
    float3 color;
    float size;
    float4 waterPlane;
    float waterSign;
};

static const float pi = 3.14159265;
float3 linearColour(float3 v) { __intrinsic_asm "srgb_to_linear"; }
float3 srgbColour(float3 v) { __intrinsic_asm "linear_to_srgb"; }
float4 normalOf(float4 v) { __intrinsic_asm "decodeNormal"; }

float sunShadowedDiffuse(float da, float shadow)
{
#if MULTIPLY
    return da * (isnan(shadow) ? 1. : clamp(shadow, 0., 1.));
#else
    return min(da, shadow);
#endif
}

float3 clampHDRRange(float3 v)
{
    v = select(isinf(v), float3(1), v);
    v = select(isnan(v), float3(0), v);
    return clamp(v, 0., 11.2);
}

float calcLegacyDistanceAttenuation(float d, float falloff)
{
    float attenuation = 1. - clamp((d + falloff) / (1. + falloff), 0., 1.);
    return attenuation * attenuation * 2.;
}

void calcHalfVectors(float3 lv, float3 n, float3 v, out float3 h, out float3 l,
                     out float nh, out float nl, out float nv, out float vh, out float lightDist)
{
    l = normalize(lv);
    h = normalize(l + v);
    nh = clamp(dot(n, h), .000001, 1.);
    nl = clamp(dot(n, l), .000001, 1.);
    nv = clamp(dot(n, v), .000001, 1.);
    vh = clamp(dot(v, h), .000001, 1.);
    lightDist = length(lv);
}

bool clipProjectedLightVars(float3 centre, float3 pos, out float dist, out float depth,
                            out float3 lv, out float4 projected)
{
    lv = centre - pos;
    dist = length(lv);
    depth = 0.;
    projected = 0.;
    if (dist >= size) return true;
    dist /= size;
    depth = -dot(lv, proj_n);
    projected = mul(float4(pos, 1), proj_mat);
    bool clipped = projected.z < 0.;
    projected.xyz /= projected.w;
    return clipped;
}

float4 getNormRaw(float2 uv) { return normalMap.Sample(uv); }
float4 getNorm(float2 uv) { return normalOf(getNormRaw(uv)); }
float getDepth(float2 uv) { return depthMap.Sample(uv); }

float linearDepth(float d, float nearZ, float farZ)
{
    d = d * 2. - 1.;
    return nearZ * 2. * farZ / (farZ + nearZ - d * (farZ - nearZ));
}

float linearDepth01(float d, float nearZ, float farZ)
{
    return linearDepth(d, nearZ, farZ) / farZ;
}

float3 getPositionWithNDC(float3 ndc)
{
    float4 p = mul(float4(ndc, 1), inv_proj);
    return p.xyz / p.w;
}

float4 getPositionWithDepth(float2 uv, float depth)
{
    float3 ndc = float3(uv * 2. - 1., 2. * depth - 1.);
    return float4(getPositionWithNDC(ndc), 1.);
}

float4 getPosition(float2 uv)
{
    float4 ndc = float4(uv * 2. - 1., 2. * getDepth(uv) - 1., 1.);
    float4 p = mul(ndc, inv_proj);
    p /= p.w;
    p.w = 1.;
    return p;
}

float2 getScreenCoord(float4 projected) { return projected.xy / projected.w * .5 + .5; }
float2 getScreenXY(float4 projected) { return getScreenCoord(projected) * screen_res; }

float4 projectedTexel(float2 uv, float lod)
{
    float4 texel = projectionMap.SampleLevel(uv, lod);
    texel.xyz = linearColour(texel.xyz);
    return texel;
}

float3 getProjectedLightAmbiance(float base, float attenuation, float lit, float nl, float noise, float2 uv)
{
    float2 p = uv - .5;
    float4 texel = projectedTexel(uv, proj_lod) * min(clamp((.25 - dot(p, p)) / .25, 0., 1.), 1.);
    base += proj_ambiance;
    base += (nl * nl * .5 + .5) * proj_ambiance;
    base *= attenuation * noise;
    base = min(base, 1. - lit);
    return base * color * (texel.rgb * texel.a);
}

float3 getProjectedLightDiffuseColor(float depth, float2 uv)
{
    float lod = clamp((depth - proj_focus) / proj_range, 0., 1.) * proj_lod;
    float4 texel = projectedTexel(uv, lod);
    float2 p = .5 - abs(uv - .5);
    float edge = .25 * min(lod / (proj_lod * .5), 1.);
    texel *= clamp(min(p.x, p.y) / edge, 0., 1.);
    return color * texel.rgb * texel.a;
}

float4 texture2DLodSpecular(float2 uv, float lod)
{
    float2 p = .5 - abs(uv - .5);
    float d = min(p.x, p.y);
    d *= min(1., d * (proj_lod - lod));
    float edge = .25 * min(lod / (proj_lod * .5), 1.);
    return projectedTexel(uv, lod) * clamp(d / edge, 0., 1.);
}

float3 hue_to_rgb(float hue)
{
    if (hue > 1.) return .5;
    float3 c = abs(hue * 6. - float3(3, 2, 4)) * float3(1, -1, -1) + float3(-1, 2, 2);
    return clamp(c, 0., 1.);
}

float2 BRDF(float nv, float roughness)
{
    return brdfLut.Sample(float2(nv, roughness)).rg;
}

void pbrIbl(float3 diffuseColor, float3 specularColor, float3 radiance, float3 irradiance,
            float ao, float nv, float roughness, out float3 diff, out float3 spec)
{
    float2 brdf = BRDF(clamp(nv, 0., 1.), 1. - roughness);
    diff = irradiance * diffuseColor * ao;
    spec = radiance * (specularColor * brdf.x + brdf.y) * ao;
}

float geometricAttenuation(float d, float r)
{
    // Keep the two uses of roughness squared independent, as in the
    // original GL expression. Sharing a temporary changes FMA rounding.
    return 2. * d / (d + sqrt(r * r + (1. + (-r) * r) * (d * d)));
}

void pbrPunctual(float3 diffuseColor, float3 specularColor, float roughness, float metallic,
                 float3 n, float3 v, float3 l, out float nl, out float3 diff, out float3 spec)
{
    roughness = max(roughness, 8. / 255.);
    float alpha = roughness * roughness;
    float reflectance = max(max(specularColor.r, specularColor.g), specularColor.b);
    float3 grazing = clamp(reflectance * 25., 0., 1.);
    float3 h = normalize(l + v);
    nl = clamp(dot(n, l), .001, 1.);
    float nv = clamp(abs(dot(n, v)), .001, 1.);
    float nh = clamp(dot(n, h), 0., 1.);
    float vh = clamp(dot(v, h), 0., 1.);
    float3 F = specularColor + (grazing - specularColor) * pow(clamp(1. - vh, 0., 1.), 5.);
    float G = geometricAttenuation(nl, alpha) * geometricAttenuation(nv, alpha);
    float sq = alpha * alpha;
    float f = (nh * sq - nh) * nh + 1.;
    float D = sq / (pi * f * f);
    diff = (1. - F) * (diffuseColor / pi);
    spec = F * G * D / (4. * nl * nv);
}

float3 pbrCalcPointLightOrSpotLight(float3 diffuseColor, float3 specularColor, float roughness,
                                    float metallic, float3 n, float3 p, float3 v, float3 lp,
                                    float3 ld, float3 lightColor, float radius, float falloff,
                                    float pointLight, float ambiance)
{
    float3 result = 0.;
    float3 lv = lp - p;
    float lightDist = length(lv);
    float d = lightDist / radius;
    if (d <= 1.)
    {
        lv /= lightDist;
        float attenuation = calcLegacyDistanceAttenuation(d, falloff);
        float spot = max(dot(-ld, lv), pointLight);
        float3 intensity = spot * spot * attenuation * lightColor * 3.;
        float nl;
        float3 diff, spec;
        pbrPunctual(diffuseColor, specularColor, roughness, metallic, n, v, lv, nl, diff, spec);
        result = intensity * clamp(nl * (diff + spec), 0., 10.);
    }
    return result * (classic_mode > 0 ? .9 : 1.);
}

void calcDiffuseSpecular(float3 base, float metallic, inout float3 diffuseColor, inout float3 specularColor)
{
    float3 f0 = .04;
    diffuseColor = base * (1. - f0) * (1. - metallic);
    specularColor = lerp(f0, base, metallic);
}

float3 pbrBaseLight(float3 diffuseColor, float3 specularColor, float metallic, float3 v,
                    float3 n, float roughness, float3 light, float3 sunlit, float shadow,
                    float3 radiance, float3 irradiance, float3 emissive, float ao, float3 additive, float3 atten)
{
    float nv = clamp(abs(dot(n, v)), .001, 1.);
    float3 iblDiff, iblSpec;
    pbrIbl(diffuseColor, specularColor, radiance, irradiance, ao, nv, roughness, iblDiff, iblSpec);
    float3 diff, spec;
    float nl;
    pbrPunctual(diffuseColor, specularColor, roughness, metallic, n, v, normalize(light), nl, diff, spec);
    float3 result = iblDiff;
    if (classic_mode > 0)
    {
        float da = pow(nl, 1.2);
#if MULTIPLY
        float3 sun = da;
#else
        float3 sun = min(da, shadow);
#endif
        sun = linearColour(srgbColour(sun) * sunlit * .7) * pi;
        float3 ambient = linearColour(irradiance * .9) * diffuseColor;
        float3 direct = clamp(sun * ((diff + spec) * shadow), 0., 10.);
        result = linearColour(srgbColour(ambient) + (srgbColour(direct) * 1.1));
    }
    else
    {
        result += clamp(nl * (diff + spec), 0., 10.) * sunlit * 3. * shadow;
    }
    return result + iblSpec + emissive;
}

void waterClip(float3 pos)
{
    float side = dot(pos, waterPlane.xyz) + waterPlane.w;
    if (waterSign > 0. ? side < 0. : side > 0.) discard;
}

[shader("fragment")]
float4 checkDeferred(float4 q : TEXCOORD0, float3 n : TEXCOORD1, float3 p : TEXCOORD2) : SV_Target
{
    __requirePrelude("vec4 decodeNormal(vec4);");
    __requirePrelude("vec3 srgb_to_linear(vec3);");
    __requirePrelude("vec3 linear_to_srgb(vec3);");
    waterClip(p);
    float3 h, l, lv;
    float nh, nl, nv, vh, dist, d, z;
    float4 projected;
    calcHalfVectors(q.xyz, n, p, h, l, nh, nl, nv, vh, dist);
    bool clipped = clipProjectedLightVars(n, p, d, z, lv, projected);
    float2 uv = getScreenCoord(q);
    float4 result = getNorm(uv) + getNormRaw(uv) + getPosition(uv) + getPositionWithDepth(uv, q.z);
    result += float4(getScreenXY(q), linearDepth01(q.z, q.w, dist), sunShadowedDiffuse(nh, nl));
    result += texture2DLodSpecular(uv, z);
    float3 diff = 0., spec = 0.;
    calcDiffuseSpecular(q.xyz, q.w, diff, spec);
    float3 value = pbrBaseLight(diff, spec, nl, lv, n, vh, h, q.xyz, d, l, n, p, nv, p, n);
    value += pbrCalcPointLightOrSpotLight(diff, spec, q.w, q.x, n, p, l, h, lv, q.xyz, d, z, q.y, dist);
    value += getProjectedLightDiffuseColor(z, uv);
    value += getProjectedLightAmbiance(d, dist, nh, nl, nv, uv);
    return result + float4(clampHDRRange(value) + hue_to_rgb(vh), float(clipped));
}
