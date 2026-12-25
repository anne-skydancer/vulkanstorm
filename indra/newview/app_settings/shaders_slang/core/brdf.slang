// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

module brdf;

import lights.light_common;

static const float kPi = 3.14159265;

// Exact port of pbrPunctual() from class1/deferred/deferredUtil.glsl:434-533.
// Keeps identical GGX distribution (no artificial denominator floor that suppresses polished highlights),
// Schlick-GGX geometric occlusion, Fresnel reflectance90, and Lambertian diffuse response.
public void pbrPunctual(float3 diffuseColor,
                        float3 specularColor,
                        float perceptualRoughness,
                        float metallic,
                        float3 n,
                        float3 v,
                        float3 l,
                        out float nl,
                        out float3 diff,
                        out float3 spec)
{
    perceptualRoughness = max(perceptualRoughness, 8.0 / 255.0);
    float alphaRoughness = perceptualRoughness * perceptualRoughness;

    float reflectance = max(max(specularColor.r, specularColor.g), specularColor.b);
    float reflectance90 = clamp(reflectance * 25.0, 0.0, 1.0);
    float3 r0 = specularColor;
    float3 r90 = float3(1.0, 1.0, 1.0) * reflectance90;

    float3 h = normalize(l + v);
    float NdotL = clamp(dot(n, l), 0.001, 1.0);
    float NdotV = clamp(abs(dot(n, v)), 0.001, 1.0);
    float NdotH = clamp(dot(n, h), 0.0, 1.0);
    float VdotH = clamp(dot(v, h), 0.0, 1.0);

    // Fresnel (specularReflection)
    float3 F = r0 + (r90 - r0) * pow(clamp(1.0 - VdotH, 0.0, 1.0), 5.0);

    // Geometric occlusion (Smith GGX with alphaRoughness)
    float r2 = alphaRoughness * alphaRoughness;
    float attenuationL = 2.0 * NdotL / (NdotL + sqrt(r2 + (1.0 - r2) * (NdotL * NdotL)));
    float attenuationV = 2.0 * NdotV / (NdotV + sqrt(r2 + (1.0 - r2) * (NdotV * NdotV)));
    float G = attenuationL * attenuationV;

    // Microfacet distribution (Trowbridge-Reitz GGX)
    float f = (NdotH * r2 - NdotH) * NdotH + 1.0;
    float D = r2 / (kPi * f * f);

    nl = NdotL;
    diff = (float3(1.0) - F) * (diffuseColor / kPi);
    spec = (F * G * D) / (4.0 * NdotL * NdotV);
}

// Unified direct-lighting BRDF (exact SL pbrPunctual metallic-roughness PBR & classic Lambertian fallback).
public float3 shadeDirect(SurfaceData surface, LightSample light, float3 shadowRgb)
{
    if (!light.valid)
    {
        return float3(0.0);
    }

    float3 n = surface.normalView;
    float3 l = light.dir;
    float3 v = normalize(-surface.posView);
    float ndotl = max(dot(n, l), 0.0);
    if (ndotl <= 0.0 && light.ambiance <= 0.0)
    {
        return float3(0.0);
    }

    float3 incident = light.radiance * shadowRgb;
    if (surface.isPbr < 0.5)
    {
        float diff = max(ndotl, light.ambiance);
        return (surface.albedo * (1.0 / kPi)) * incident * diff;
    }

    float3 f0 = float3(0.04);
    float3 diffuseColor = surface.albedo * (float3(1.0) - f0) * (1.0 - surface.metallic);
    float3 specularColor = lerp(f0, surface.albedo, surface.metallic);

    float nl;
    float3 diffPunc;
    float3 specPunc;
    pbrPunctual(diffuseColor, specularColor, surface.roughness, surface.metallic, n, v, l, nl, diffPunc, specPunc);
    return incident * clamp(nl * (diffPunc + specPunc), float3(0.0), float3(10.0));
}
