// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

module brdf;

import lights.light_common;

static const float kPi = 3.14159265359;

float distributionGgx(float ndoth, float a2)
{
    float denom = ndoth * ndoth * (a2 - 1.0) + 1.0;
    return a2 / max(kPi * denom * denom, 1.0e-5);
}

float geometrySmith(float ndotv, float ndotl, float roughness)
{
    float r = roughness + 1.0;
    float k = (r * r) * 0.125;
    float gv = ndotv / (ndotv * (1.0 - k) + k);
    float gl = ndotl / (ndotl * (1.0 - k) + k);
    return gv * gl;
}

float3 fresnelSchlick(float cosTheta, float3 f0)
{
    float x = clamp(1.0 - cosTheta, 0.0, 1.0);
    float x2 = x * x;
    return f0 + (1.0 - f0) * (x2 * x2 * x);
}

// Unified direct-lighting BRDF (GGX metallic-roughness PBR & classic Lambertian fallback).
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

    float ndotv = max(dot(n, v), 1.0e-4);
    float3 h = normalize(l + v);
    float ndoth = max(dot(n, h), 0.0);
    float vdoth = max(dot(v, h), 0.0);

    float rough = clamp(surface.roughness, 0.04, 1.0);
    float a = rough * rough;
    float a2 = a * a;

    float3 f0 = lerp(float3(0.04), surface.albedo, surface.metallic);
    float3 F = fresnelSchlick(vdoth, f0);
    float  D = distributionGgx(ndoth, a2);
    float  G = geometrySmith(ndotv, max(ndotl, 1.0e-4), rough);

    float3 spec = (D * G * F) / max(4.0 * ndotv * max(ndotl, 1.0e-4), 1.0e-4);
    float3 kd = (float3(1.0) - F) * (1.0 - surface.metallic);
    float3 diff = kd * surface.albedo * (1.0 / kPi);

    return (diff + spec) * incident * max(ndotl, light.ambiance * 0.25);
}
