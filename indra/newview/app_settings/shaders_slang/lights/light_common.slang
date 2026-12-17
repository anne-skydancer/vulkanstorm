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
    public float  roughness;   // Linear perceptual roughness [0, 1] (brdf.slang floors it at 8/255)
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

// Second Life legacy distance attenuation curve (exact match to deferredUtil.glsl:109-117 calcLegacyDistanceAttenuation).
public float calcSlDistanceAttenuation(float distance, float falloff)
{
    float dist_atten = 1.0 - clamp((distance + falloff) / (1.0 + falloff), 0.0, 1.0);
    dist_atten *= dist_atten;
    // Tweak falloff slightly to match pre-EEP attenuation (matches deferredUtil.glsl)
    dist_atten *= 2.0;
    return dist_atten;
}
