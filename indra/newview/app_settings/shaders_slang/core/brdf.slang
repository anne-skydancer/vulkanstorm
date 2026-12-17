// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

module brdf;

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
