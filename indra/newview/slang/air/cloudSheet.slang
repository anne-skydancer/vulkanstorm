// SPDX-License-Identifier: GPL-3.0-or-later
#include "dome.slang"

struct Sheet
{
    float blend_factor;
    float3 cloud_pos_density1;
    float3 cloud_pos_density2;
    float cloud_scale;
    float cloud_variance;
    float cloud_shadow;
    float3 lightnorm;
    float2 ctm_tc0;
    float2 ctm_tc_span;
    float ctm_altitude_blend;
    float4 ctm_optics;
};
[[vk::binding(5, 0)]] ConstantBuffer<Sheet> sheet;
[[vk::binding(1, 0)]] Sampler2D<float4> cloud_noise_texture;
[[vk::binding(2, 0)]] Sampler2D<float4> cloud_noise_texture_next;

float cloudNoise(float2 uv)
{
    float a = cloud_noise_texture.Sample(uv).r;
    float b = cloud_noise_texture_next.Sample(uv).r;
    return lerp(a, b, sheet.blend_factor);
}

// The same disturbance and opacity curves drive the visible cloud layer
// and its light transmittance map. The receiver uses a separate UV basis.
float cover(float2 coarse, float2 shaded, float2 fine, float2 dark, float altitude, inout float density)
{
    float2 warp = float2(cloudNoise(coarse / 8.0), cloudNoise((fine + coarse) / 16.0));
    float2 detail = float2(cloudNoise((coarse + fine) / 4.0), cloudNoise((dark + shaded) / 8.0));
    warp = warp * sheet.cloud_variance * (1.0 - sheet.cloud_scale * 0.25);
    detail = detail * sheet.cloud_variance * (1.0 - sheet.cloud_scale * 0.25);
    float variation = min(1.0, (warp.x * 2.0 + warp.y * 2.0 + detail.x + detail.y) * 4.0);
    density *= 1.0 - variation * variation;
    coarse += sheet.cloud_pos_density1.xy + warp * 0.2;
    fine += sheet.cloud_pos_density2.xy;
    float sample = cloudNoise(coarse) - 0.5 + (cloudNoise(fine) - 0.5) * sheet.cloud_pos_density2.z;
    float alpha = min(max(sample + density, 0.0) * 10.0 * sheet.cloud_pos_density1.z, 1.0);
    alpha = 1.0 - alpha * alpha;
    alpha = 1.0 - alpha * alpha;
    return clamp(alpha * altitude, 0.0, 1.0);
}

[shader("fragment")]
SkySurface cloudsF(float2 vary_texcoord0 : TEXCOORD0, float2 vary_texcoord1 : TEXCOORD1,
                   float2 vary_texcoord2 : TEXCOORD2, float2 vary_texcoord3 : TEXCOORD3,
                   float3 vary_CloudColorSun : TEXCOORD4, float3 vary_CloudColorAmbient : TEXCOORD5,
                   float vary_CloudDensity : TEXCOORD6, float altitude_blend_factor : TEXCOORD7)
{
    if (sheet.cloud_scale < 0.001) discard;
    float density = vary_CloudDensity;
    float alpha = cover(vary_texcoord0, vary_texcoord1, vary_texcoord2, vary_texcoord3, altitude_blend_factor, density);
    float opacity = cloudNoise(vary_texcoord1 + sheet.cloud_pos_density1.xy) - 0.5;
    opacity = 1.0 - min(max(opacity + density, 0.0) * 2.5 * sheet.cloud_pos_density1.z, 1.0);
    opacity = 1.0 - opacity * opacity;
    float3 light = vary_CloudColorSun * (1.0 - opacity) + vary_CloudColorAmbient;
    return packSky(float4(clamp(light, 0.0, 1.0) * 2.0, alpha), 0);
}

[shader("fragment")]
float4 cloudShadowMapF(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    if (sheet.cloud_scale < 0.001) return float4(1, 0, 0, 1);
    float2 uv = sheet.ctm_tc0 + vary_fragcoord * sheet.ctm_tc_span;
    float2 offset = uv + sheet.lightnorm.xz * 0.0125;
    float density = 2.0 * (sheet.cloud_shadow - 0.25);
    float alpha = cover(uv, offset, uv * 16.0, offset * 16.0, sheet.ctm_altitude_blend, density);
    float4 optics = sheet.ctm_optics;
    float depth = -optics.x * log(max(1.0 - alpha, optics.w));
    float direct = exp(-optics.y * depth);
    float total = 1.0 / (1.0 + optics.z * depth);
    return float4(direct, max(total - direct, 0.0), 0, 1);
}
