// SPDX-License-Identifier: GPL-3.0-or-later
#include "surfaceDraw.slang"

// The cloud layer sees the sun for longer than the ground. Keep its
// direction, extinction and sun/moon blend separate from the sky dome.
struct Sky
{
    float3 camPosLocal;
    float3 lightnorm;
    float3 sunlight_color;
    float3 moonlight_color;
    float3 ambient_color;
    float3 blue_horizon;
    float3 blue_density;
    float haze_horizon;
    float haze_density;
    float cloud_shadow;
    float density_multiplier;
    float max_y;
    float3 glow;
    float sun_moon_blend;
    float3 sun_glow_norm;
    float3 moon_glow_norm;
    float3 cloud_light_transmittance;
    float3 cloud_light_dir;
    float cloud_moon_blend;
    float3 cloud_color;
    float cloud_scale;
    float2 cloud_parallax;
    float time;
};
[[vk::binding(5, 0)]] ConstantBuffer<Sky> sky;

struct Ray
{
    float3 direction;
    float3 extinction;
    float3 sunlight;
    float3 blue;
    float3 haze;
    float glare;
    float sunDot;

    float3 scatter(float3 direct, float3 ambient)
    {
        return blue * (direct + ambient) + haze * (direct * glare + ambient);
    }
};

Ray evaluateRay(float3 offset, bool cloud)
{
    if (offset.y > 0) offset *= sky.max_y / offset.y;
    if (offset.y < 0) offset *= -32000.0 / offset.y;
    Ray ray;
    ray.direction = normalize(offset);
    float3 axis = cloud ? sky.cloud_light_dir : sky.lightnorm;
    ray.sunDot = dot(ray.direction, cloud ? axis : sky.sun_glow_norm);
    float blend = cloud ? sky.cloud_moon_blend : sky.sun_moon_blend;
    float3 direct = cloud ? sky.sunlight_color * (1.0 - blend)
                          : lerp(sky.sunlight_color, sky.moonlight_color * 0.7, blend);
    float3 absorb = (sky.blue_density + sky.haze_density * 0.25) * (sky.density_multiplier * sky.max_y);
    float path = 1.0 / max(1e-6, max(0.0, ray.direction.y) + axis.y);
    ray.sunlight = direct * exp(-absorb * path);
    float3 sum = abs(sky.blue_density) + abs(sky.haze_density);
    if (!cloud) sum = max(sum, 1e-6);
    ray.blue = sky.blue_horizon * (sky.blue_density / sum);
    ray.haze = sky.haze_horizon * (sky.haze_density / sum);
    ray.extinction = exp(-sum * (length(offset) * sky.density_multiplier));
    float angle = max(1.0 - ray.sunDot, 0.001) * sky.glow.x;
    ray.glare = (1.0 - blend) * (pow(angle, sky.glow.z) + 0.25);
    return ray;
}

[shader("vertex")]
float4 skyV(float3 position : POSITION,
#ifdef HAS_HDRI
             out float4 vary_position : TEXCOORD4, out float3 vary_rel_pos : TEXCOORD5,
#endif
             out float3 vary_HazeColor : TEXCOORD0, out float vary_LightNormPosDot : TEXCOORD1,
             out float vary_MoonNormPosDot : TEXCOORD2, out float3 vary_sky_dir : TEXCOORD3) : SV_Position
{
    float4 clip = mul(float4(position, 1), draw.modelview_projection_matrix);
    vary_sky_dir = position - sky.camPosLocal;
    float3 offset = vary_sky_dir + float3(0, 50, 0);
#ifdef HAS_HDRI
    vary_position = clip;
    vary_rel_pos = offset;
#endif
    Ray ray = evaluateRay(offset, false);
    vary_LightNormPosDot = ray.sunDot;
    vary_MoonNormPosDot = dot(ray.direction, sky.moon_glow_norm);
    float3 skyColor = ray.scatter(ray.sunlight, sky.ambient_color) * (1.0 - ray.extinction);
    float3 bounce = sky.ambient_color + max(0.0, 1.0 - sky.ambient_color) * sky.cloud_shadow * 0.5;
    float3 below = ray.scatter(ray.sunlight * max(0.0, 1.0 - sky.cloud_shadow), bounce);
    vary_HazeColor = skyColor + (below - skyColor) * (1.0 - sqrt(sqrt(ray.extinction)));
    return clip;
}

__target_intrinsic(glsl, "srgb_to_linear")
float3 decodeSun(float3 encoded);
__target_intrinsic(glsl, "linear_to_srgb_unclamped")
float3 encodeSun(float3 radiance);

[shader("vertex")]
float4 cloudsV(float3 position : POSITION, float2 texcoord0 : TEXCOORD0,
                out float3 vary_CloudColorSun : TEXCOORD0, out float3 vary_CloudColorAmbient : TEXCOORD1,
                out float vary_CloudDensity : TEXCOORD2, out float altitude_blend_factor : TEXCOORD3,
                out float2 vary_texcoord0 : TEXCOORD4, out float2 vary_texcoord1 : TEXCOORD5,
                out float2 vary_texcoord2 : TEXCOORD6, out float2 vary_texcoord3 : TEXCOORD7) : SV_Position
{
    float2 uv = float2(-texcoord0.x, texcoord0.y);
    vary_texcoord0 = (uv - 0.5) / sky.cloud_scale + 0.5 + sky.cloud_parallax;
    vary_texcoord1 = vary_texcoord0 + sky.lightnorm.xz * 0.0125;
    vary_texcoord2 = vary_texcoord0 * 16;
    vary_texcoord3 = vary_texcoord1 * 16;
    float3 offset = position - sky.camPosLocal + float3(0, 50, 0);
    altitude_blend_factor = offset.y < 0 ? 0 : saturate((offset.y + 512.0) / sky.max_y);
    Ray ray = evaluateRay(offset, true);
    float3 ambient = sky.ambient_color + (1.0 - sky.ambient_color) * sky.cloud_shadow * 0.5;
    float3 below = ray.scatter(ray.sunlight * (1.0 - sky.cloud_shadow), ambient);
    float3 sun = encodeSun(decodeSun(sky.sunlight_color) * sky.cloud_light_transmittance);
    float3 transmission = sqrt(ray.extinction);
    vary_CloudColorSun = sun * ray.glare * sky.cloud_color * transmission;
    vary_CloudColorAmbient = ambient * sky.cloud_color * transmission + below * (1.0 - transmission);
    vary_CloudDensity = 2.0 * (sky.cloud_shadow - 0.25);
    return mul(float4(position, 1), draw.modelview_projection_matrix);
}

[shader("vertex")]
float4 cloudsVolCompositeV(float3 position : POSITION) : SV_Position
{
    return float4(position.xy, 1, 1);
}

[shader("vertex")]
float4 moonV(float3 position : POSITION, float2 texcoord0 : TEXCOORD0,
             out float2 vary_texcoord0 : TEXCOORD0) : SV_Position
{
    float4 clip = mul(float4(position, 1), draw.modelview_projection_matrix);
    clip.z = clip.w * 0.999991;
    vary_texcoord0 = animated(texcoord0);
    return clip;
}

[shader("vertex")]
float4 sunDiscV(float3 position : POSITION, float2 texcoord0 : TEXCOORD0,
                out float2 vary_texcoord0 : TEXCOORD0, out float sun_fade : TEXCOORD1) : SV_Position
{
    float4 clip = mul(float4(position - float3(0, 0, 50), 1), draw.modelview_projection_matrix);
    clip.z = clip.w * 0.999999;
    atmosphere(clip.xyz);
    sun_fade = smoothstep(0.3, 1.0, (position.z + 50) / 512.0);
    vary_texcoord0 = animated(texcoord0);
    return clip;
}

// GLSL mod rounds toward negative infinity, unlike fmod.
__target_intrinsic(glsl, "mod")
float wrapTime(float seconds, float period);

[shader("vertex")]
float4 starsV(float3 position : POSITION, float4 diffuse_color : COLOR, float2 texcoord0 : TEXCOORD0,
              out float4 vertex_color : COLOR, out float2 vary_texcoord0 : TEXCOORD0,
              out float2 screenpos : TEXCOORD1) : SV_Position
{
    float4 clip = mul(float4(position, 1), draw.modelview_projection_matrix);
    screenpos = position.xy * wrapTime(sky.time, 1.25);
    vertex_color = diffuse_color;
    vary_texcoord0 = animated(texcoord0);
    return clip.xyww;
}
