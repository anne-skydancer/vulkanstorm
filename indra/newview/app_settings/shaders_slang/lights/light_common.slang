// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

module light_common;

// Shared surface and light-evaluation contracts imported by sun, moon, point_light,
// and projector modules so every light type feeds one unified shadow & BRDF path.

public struct SurfaceData
{
    public float3 posView;     // View-space position
    public float3 normalView;  // Unit shading normal (view space)
    public float3 albedo;      // Linear base color / diffuse albedo
    public float  roughness;   // Linear perceptual roughness [0.04, 1.0]
    public float  metallic;    // [0.0, 1.0]
    public float  isPbr;       // 1.0 = glTF PBR, 0.0 = classic Blinn-Phong
};

public struct LightSample
{
    public float3 dir;           // Unit vector from surface toward light (view space)
    public float3 radiance;      // Unshadowed incident linear radiance (RGB)
    public float  dist;          // Distance to emitter (m); large sentinel for directional lights
    public int    shadowViewId;  // Index into VsmLightMetaSSBO (-1 = unshadowed)
    public float  emitterSize;   // Physical radius (m) for local lights, angular radius (rad) for sun/moon
    public float  ambiance;      // Projector fill ambiance (0 for non-projectors)
    public bool   valid;         // False if culled / zero contribution
};

public interface ILight
{
    LightSample evaluate(SurfaceData surface);
};

// Second Life legacy distance attenuation curve (matches deferredUtil.glsl calcLegacyDistanceAttenuation).
public float calcSlDistanceAttenuation(float normalizedDist, float falloff)
{
    float d = clamp(normalizedDist, 0.0, 1.0);
    float denom = 1.0 + falloff * d * d;
    float fade = 1.0 - d * d;
    return max(fade / denom, 0.0);
}
