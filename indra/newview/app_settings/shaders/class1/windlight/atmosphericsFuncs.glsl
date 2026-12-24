/**
 * @file class2\windlight\atmosphericsFuncs.glsl
 *
 * $LicenseInfo:firstyear=2022&license=viewerlgpl$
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

uniform vec3  sunlight_color;
uniform vec3  moonlight_color;
uniform int   sun_up_factor;
uniform vec3  ambient_color;
uniform vec3  blue_horizon;
uniform vec3  blue_density;
uniform float haze_horizon;
uniform float haze_density;
uniform float cloud_shadow;
uniform float density_multiplier;
uniform float distance_multiplier;
uniform float max_y;
uniform vec3  glow;
uniform float scene_light_strength;
uniform float sun_moon_glow_factor;
// <Vulkanstorm> L3: each body's glow at the body, not at the blended light (lightnorm) between them
uniform vec3  sun_glow_norm;
uniform vec3  moon_glow_norm;
uniform float moon_glow_factor; // the moon's share of sun_moon_glow_factor
uniform vec3  sun_dir;          // eye space, unit (LLPipeline::bindDeferredShader): each glow is damped by its own body
uniform vec3  moon_dir;
// </Vulkanstorm>
uniform float sky_sunlight_scale;
uniform float sky_ambient_scale;
uniform int classic_mode;

// <Vulkanstorm> the sun/moon handover (stage L3): the one light the scene is lit by, with its path through the
// atmosphere already taken (LLEnvironment::updatePrimaryLight), in sunlight_color's encoding; and the share of
// the sun's shadow that shows (1 full, 0 none while the light swings from one body to the other)
uniform vec3 primary_light_color;
uniform float primary_shadow_strength;
// </Vulkanstorm>

// <Vulkanstorm> cloud shadows (stage L2 of the light study): the cloud transmittance map, a
// world-anchored 512x512 RG8 map of the light the flat cloud layer lets through, built every frame by
// deferred/cloudShadowMapF.glsl (LLCloudShadowMap): R the direct beam (the shadow; this lookup), G the
// diffuse light under the cloud (stage L4; nothing reads it yet). The map's G is 1 in the white texture bound
// when the map is off, so a reader of G must return 0 when cloud_shadow_params.x <= 0.
//   cloud_shadow_mat    eye space position -> map coordinate (xy)
//   cloud_shadow_params x strength (0: off), y 1: use the map's mean (probes, cube snapshots),
//                       z width of the fade to the mean at the map's edge, w the tap's mip level
// Only the fragment shaders look it up; with the strength at 0 no tap is made.
#ifdef FRAGMENT_SHADER
uniform sampler2D cloud_shadow_map;
uniform mat4 cloud_shadow_mat;
uniform vec4 cloud_shadow_params;

float cloudShadowTransmittance(vec3 pos_eye)
{
    if (cloud_shadow_params.x <= 0.0)
    {
        return 1.0;
    }

    // the top mip of the map is its mean (.r direct beam, .g cloud-transmitted diffuse light)
    vec2 td = textureLod(cloud_shadow_map, vec2(0.5), 9.0).rg;
    if (cloud_shadow_params.y < 0.5)
    {
        vec2 uv = (cloud_shadow_mat * vec4(pos_eye, 1.0)).xy;
        vec2 edge = min(uv, vec2(1.0) - uv);
        // the map's weight follows the sun's shadow (L3): while the light swings, the mean applies, so the
        // cloud shadows neither slide with the light nor bump its brightness
        float w = clamp(min(edge.x, edge.y) / cloud_shadow_params.z, 0.0, 1.0) * primary_shadow_strength;
        if (w > 0.0)
        {
            td = mix(td, textureLod(cloud_shadow_map, uv, cloud_shadow_params.w).rg, w);
        }
    }
    // Keep a share of the cloud-transmitted diffuse light (.g) so thick clouds soften sunshine without plunging to 0
    float t = clamp(td.r + 0.35 * td.g, 0.0, 1.0);
    return 1.0 - cloud_shadow_params.x * (1.0 - t);
}
#endif
// </Vulkanstorm>

float getAmbientClamp() { return 1.0f; }

vec3 srgb_to_linear(vec3 col);

// return colors in sRGB space
void calcAtmosphericVars(vec3 inPositionEye, vec3 light_dir, float ambFactor, out vec3 sunlit, out vec3 amblit, out vec3 additive,
                         out vec3 atten)
{
    vec3 rel_pos = inPositionEye;

    //(TERRAIN) limit altitude
    if (abs(rel_pos.y) > max_y) rel_pos *= (max_y / rel_pos.y);

    vec3  rel_pos_norm = normalize(rel_pos);
    float rel_pos_len  = length(rel_pos);

    // <Vulkanstorm> the sun's or the moon's light, through the physical atmosphere (L3). It replaces the
    // sun/moon pick and the exp(-(blue_density + haze_density/4) density_multiplier max_y / lightnorm.y)
    vec3  sunlight     = primary_light_color;
    // </Vulkanstorm>

    vec3 combined_haze = max(blue_density + vec3(haze_density), vec3(1e-6));
    vec3 blue_weight   = blue_density / combined_haze;
    vec3 haze_weight   = vec3(haze_density) / combined_haze;

    // main atmospheric scattering line integral
    float density_dist = rel_pos_len * density_multiplier;

    // Transparency (-> combined_haze)
    // ATI Bugfix -- can't store combined_haze*density_dist*distance_multiplier in a variable because the ati
    // compiler gets confused.
    combined_haze = exp(-combined_haze * density_dist * distance_multiplier);

    // final atmosphere attenuation factor
    atten = combined_haze.rgb;

    // compute haze glow
    // <Vulkanstorm> L3: the sun's glow at the sun, weighted with what is left of the factor, and the moon's at the moon, each
    // damped by its own body's direction (not the blended light's, which points at neither). A caller that passes no light
    // direction (fullbright passes vec3(0)) gets no damping to 0, as before.
    bool  has_light = dot(light_dir, light_dir) > 1e-6;
    float dampen = has_light ? max(0.0f, dot(sun_dir, rel_pos_norm)) : 0.0;
    float haze_glow = dot(rel_pos_norm, sun_glow_norm.xyz);

    // dampen sun additive contrib when not facing it...
    // SL-13539: This "if" clause causes an "additive" white artifact at roughly 77 degreees.
    //    if (length(light_dir) > 0.01)
    haze_glow *= dampen;
    // </Vulkanstorm>

    haze_glow = 1. - haze_glow;
    // haze_glow is 0 at the sun and increases away from sun
    haze_glow = max(haze_glow, .001);  // set a minimum "angle" (smaller glow.y allows tighter, brighter hotspot)
    haze_glow *= glow.x;
    // higher glow.x gives dimmer glow (because next step is 1 / "angle")
    haze_glow = clamp(pow(haze_glow, glow.z), -100000, 100000);
    // glow.z should be negative, so we're doing a sort of (1 / "angle") function

    // add "minimum anti-solar illumination"
    haze_glow += .25;

    // <Vulkanstorm> L3: the sun's share (the factor less the moon's) is exactly the factor by day (the moon's is 0)
    haze_glow *= sun_moon_glow_factor - moon_glow_factor;

    if (moon_glow_factor > 0.0)
    {
        float moon_glow = dot(rel_pos_norm, moon_glow_norm.xyz) * (has_light ? max(0.0f, dot(moon_dir, rel_pos_norm)) : 0.0);
        moon_glow = 1. - moon_glow;
        moon_glow = max(moon_glow, .001);
        moon_glow *= glow.x;
        moon_glow = clamp(pow(moon_glow, glow.z), -100000, 100000);
        moon_glow += .25;
        haze_glow += moon_glow * moon_glow_factor;
    }
    // </Vulkanstorm>

    vec3 amb_color = ambient_color;

    // increase ambient when there are more clouds
    vec3 tmpAmbient = amb_color + (vec3(1.) - amb_color) * cloud_shadow * 0.5;

    // Similar/Shared Algorithms:
    //     indra\llinventory\llsettingssky.cpp                                        -- LLSettingsSky::calculateLightSettings()
    //     indra\newview\app_settings\shaders\class1\windlight\atmosphericsFuncs.glsl -- calcAtmosphericVars()
    // haze color
    vec3 cs = sunlight.rgb * (1. - cloud_shadow);
    additive = (blue_horizon.rgb * blue_weight.rgb) * (cs + tmpAmbient.rgb) + (haze_horizon * haze_weight.rgb) * (cs * haze_glow + tmpAmbient.rgb);

    // brightness of surface both sunlight and ambient

    sunlit = sunlight.rgb;
    amblit = pow(tmpAmbient.rgb, vec3(0.9)) * 0.57;

    additive *= vec3(1.0 - combined_haze);

    // sanity clamp haze contribution
    additive = min(additive, vec3(10));
}

vec3 srgb_to_linear(vec3 col);

// provide a touch of lighting in the opposite direction of the sun light
    // so areas in shadow don't lose all detail
float ambientLighting(vec3 norm, vec3 light_dir)
{
    float ambient = min(abs(dot(norm.xyz, light_dir.xyz)), 1.0);
    ambient *= 0.5;
    ambient *= ambient;
    ambient = (1.0 - ambient);
    return ambient;
}

// return amblit and sunlit in linear space (sunlit stays in sRGB space only when classic_mode is on), additive in sRGB space
void calcAtmosphericVarsLinear(vec3 inPositionEye, vec3 norm, vec3 light_dir, out vec3 sunlit, out vec3 amblit, out vec3 additive,
                         out vec3 atten)
{
    calcAtmosphericVars(inPositionEye, light_dir, 1.0, sunlit, amblit, additive, atten);

    amblit *= ambientLighting(norm, light_dir);

    if (classic_mode < 1)
    {
        amblit = srgb_to_linear(amblit);
        amblit = vec3(dot(amblit, vec3(0.2126, 0.7152, 0.0722)));
        sunlit = srgb_to_linear(sunlit);
    }

#ifdef FRAGMENT_SHADER
    // <Vulkanstorm> the clouds dim the direct light (L2). L2b: the beam multiplies LINEAR light, the sun's and the moon's
    // alike (the map's value is a share of the light's energy). The classic mode keeps sunlit encoded, as it always did.
    sunlit *= cloudShadowTransmittance(inPositionEye);
    // </Vulkanstorm>
#endif

    // multiply to get similar colors as when the "scaleSoftClip" implementation was doubling color values
    // (allows for mixing of light sources other than sunlight e.g. reflection probes)
    sunlit *= sky_sunlight_scale;
    amblit *= sky_ambient_scale;
}
