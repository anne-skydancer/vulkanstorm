// SPDX-License-Identifier: GPL-3.0-or-later
// Vertex and fragment shaders share the same atmosphere. Cloud-map
// modulation happens only at the fragment, in linear radiance.
struct Air
{
    float3 ambient_color;
    float3 blue_horizon;
    float3 blue_density;
    float haze_horizon;
    float haze_density;
    float cloud_shadow;
    float density_multiplier;
    float distance_multiplier;
    float max_y;
    float3 glow;
    float sun_moon_glow_factor;
    float3 sun_glow_norm;
    float3 moon_glow_norm;
    float moon_glow_factor;
    float3 sun_dir;
    float3 moon_dir;
    float sky_sunlight_scale;
    float sky_ambient_scale;
    int classic_mode;
    float3 primary_light_color;
    float primary_shadow_strength;
    float4x4 cloud_shadow_mat;
    float4 cloud_shadow_params;
};
[[vk::binding(5, 0)]] ConstantBuffer<Air> air;

#ifdef FRAGMENT_SHADER
[[vk::binding(2, 0)]] Sampler2D<float4> cloud_shadow_map;

float cloudShadowTransmittance(float3 eye)
{
    float4 params = air.cloud_shadow_params;
    if (params.x <= 0.0) return 1.0;
    // RG8 stores the beam and additional diffuse transmission. Blend
    // both across the border before applying the M5 diffuse share.
    float2 transmission = cloud_shadow_map.SampleLevel(float2(0.5), 9).rg;
    if (params.y < 0.5)
    {
        float2 uv = mul(float4(eye, 1), air.cloud_shadow_mat).xy;
        float2 border = min(uv, 1.0 - uv);
        float weight = clamp(min(border.x, border.y) / params.z, 0.0, 1.0) * air.primary_shadow_strength;
        if (weight > 0) transmission = lerp(transmission, cloud_shadow_map.SampleLevel(uv, params.w).rg, weight);
    }
    float transmitted = clamp(transmission.r + 0.35 * transmission.g, 0.0, 1.0);
    return 1.0 - params.x * (1.0 - transmitted);
}
#endif

float getAmbientClamp() { return 1.0; }

float bodyGlow(float3 ray, float3 axis, float3 source, bool lit)
{
    float damping = lit ? max(0.0, dot(source, ray)) : 0.0;
    float angle = 1.0 - dot(ray, axis) * damping;
    float scaled = max(angle, 0.001) * air.glow.x;
    return clamp(pow(scaled, air.glow.z), -100000.0, 100000.0) + 0.25;
}

void calcAtmosphericVars(float3 eye, float3 direction, float factor, out float3 sun, out float3 ambient,
                         out float3 additive, out float3 attenuation)
{
    if (abs(eye.y) > air.max_y) eye *= air.max_y / eye.y;
    float3 ray = normalize(eye);
    float3 extinction = max(air.blue_density + air.haze_density, 1e-6);
    float3 blue = air.blue_density / extinction;
    float3 haze = air.haze_density / extinction;
    float path = length(eye) * air.density_multiplier;
    attenuation = exp(-extinction * path * air.distance_multiplier);

    // The primary direction blends at dusk, but each glow stays on its
    // own sun or moon direction. A zero direction disables both lobes.
    bool lit = dot(direction, direction) > 1e-6;
    float halo = bodyGlow(ray, air.sun_glow_norm, air.sun_dir, lit)
               * (air.sun_moon_glow_factor - air.moon_glow_factor);
    if (air.moon_glow_factor > 0.0)
        halo += bodyGlow(ray, air.moon_glow_norm, air.moon_dir, lit) * air.moon_glow_factor;

    float3 bounce = air.ambient_color + (1.0 - air.ambient_color) * air.cloud_shadow * 0.5;
    float3 direct = air.primary_light_color * (1.0 - air.cloud_shadow);
    float3 scattering = air.blue_horizon * blue * (direct + bounce)
                      + air.haze_horizon * haze * (direct * halo + bounce);
    additive = min(scattering * (1.0 - attenuation), 10.0);
    sun = air.primary_light_color;
    ambient = pow(bounce, 0.9) * 0.57;
}

float ambientLighting(float3 n, float3 direction)
{
    float hemi = min(abs(dot(n, direction)), 1.0) * 0.5;
    return 1.0 - hemi * hemi;
}

__target_intrinsic(glsl, "srgb_to_linear")
float3 decode(float3 value);

void calcAtmosphericVarsLinear(float3 eye, float3 n, float3 direction, out float3 sun, out float3 ambient,
                               out float3 additive, out float3 attenuation)
{
    calcAtmosphericVars(eye, direction, 1, sun, ambient, additive, attenuation);
    ambient *= ambientLighting(n, direction);
    if (air.classic_mode < 1)
    {
        ambient = dot(decode(ambient), float3(0.2126, 0.7152, 0.0722));
        sun = decode(sun);
    }
#ifdef FRAGMENT_SHADER
    sun *= cloudShadowTransmittance(eye);
#endif
    sun *= air.sky_sunlight_scale;
    ambient *= air.sky_ambient_scale;
}

// Keep the full set of shared functions visible to the library exporter.
#ifdef FRAGMENT_SHADER
[shader("fragment")]
void airCheck(float4 pixel : SV_Position, out float4 beam : SV_Target0, out float4 fill : SV_Target1,
              out float4 scatter : SV_Target2, out float4 transmission : SV_Target3)
{
    float2 xy = pixel.xy - float2(118.5, 67.5);
    float3 eye = float3(xy * float2(20.0, 76.0), -101.5);
    float3 normal = normalize(float3(xy, 7.31));
    float3 lamp = xy.x < 0 ? float3(0) : normalize(float3(0.35, -0.26, 0.9));
    float3 sun, ambient, additive, attenuation;
    calcAtmosphericVarsLinear(eye, normal, lamp, sun, ambient, additive, attenuation);
    beam = float4(sun, getAmbientClamp());
    fill = float4(ambient, 1);
    scatter = float4(additive, 1);
    transmission = float4(attenuation, 1);
}
#else
[shader("vertex")]
float4 airCheck(float3 eye : POSITION, float3 normal : NORMAL) : SV_Position
{
    float3 sun, ambient, additive, attenuation;
    calcAtmosphericVarsLinear(eye, normal, normal, sun, ambient, additive, attenuation);
    return float4(sun + ambient + additive + attenuation, getAmbientClamp());
}
#endif
