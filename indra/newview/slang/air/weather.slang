// SPDX-License-Identifier: GPL-3.0-or-later
// Cloudscape weather, Copyright (C) 2026 Anne Skydancer. The primary
// cover uses the Aurora Viewer weather cut, retaining the heap knee.
struct Weather
{
    float blend_factor;
    float4 cvw_sky;
    float4 cvw_density1;
    float4 cvw_density2;
    float4 cvw_cover;
    float4 cvw_growth;
    float4 cvw_mean;
};
[[vk::binding(5, 0)]] ConstantBuffer<Weather> weather;
[[vk::binding(1, 0)]] Sampler2D<float4> cloud_noise_texture;
[[vk::binding(2, 0)]] Sampler2D<float4> cloud_noise_texture_next;
[[vk::binding(3, 0)]] Sampler3D<float4> cloud_vol_base;

float noiseAt(float2 uv)
{
    return lerp(cloud_noise_texture.Sample(uv).r, cloud_noise_texture_next.Sample(uv).r, weather.blend_factor);
}

float centered(float value, float mean)
{
    return clamp((value - mean) / max(max(mean, 1.0 - mean), 1e-6), -1.0, 1.0);
}

// Each wave repeats over a whole number of tiles, preserving the mean
// when the weather texture changes its number of tile periods.
float patchAt(float2 p, float phase)
{
    const float tau = 6.283185307179586;
    float a = cos(tau * (p.x + phase * 0.37));
    float b = cos(tau * (p.y + phase * 0.61));
    float c = cos(tau * (p.x + p.y + phase * 0.13));
    float d = cos(tau * (2.0 * p.x - p.y + phase * 0.79));
    return 0.5 + 0.5 * (0.3 * a + 0.3 * b + 0.2 * c + 0.2 * d);
}

float modulated(float cover, float variation)
{
    return cover * (1.0 + (1.0 - cover) * variation);
}

// Keep the complementary gain in each band's multiply. Materializing it
// once across both bands changes contracted arithmetic on the GL driver.
float generatedBand(float patch, float sampleValue, float mean, float growth)
{
    return (1.0 - growth) * centered(patch, 0.5) + growth * centered(sampleValue, mean);
}

[shader("fragment")]
float4 cloudsVolWeatherF(float4 pixel : SV_Position) : SV_Target
{
    float2 uv = pixel.xy / weather.cvw_density1.z;
    float2 coarse = float2(weather.cvw_density1.w + uv.x * weather.cvw_sky.w,
                           0.5 - uv.y * weather.cvw_sky.w);
    float2 fine = coarse * 16;
    float amplitude = weather.cvw_sky.z * (1.0 - weather.cvw_sky.y * 0.25);
    float2 warp = float2(noiseAt(coarse / 8.0), noiseAt((fine + coarse) / 16.0)) * amplitude;
    float2 small = float2(noiseAt((coarse + fine) / 4.0), noiseAt((fine + coarse) / 8.0)) * amplitude;
    coarse += weather.cvw_density1.xy + warp * 0.2;
    fine += weather.cvw_density2.xy;
    float variance = min(1.0, (warp.x * 2.0 + warp.y * 2.0 + small.x + small.y) * 4.0);
    float density = 2.0 * (weather.cvw_sky.x - 0.25) * (1.0 - variance * variance);
    float detail = noiseAt(fine);
    float shape = noiseAt(coarse) - 0.5 + (detail - 0.5) * weather.cvw_density2.z;
    float cover = smoothstep(-0.05, 0.45, shape + density);
    float coverage = smoothstep(0.0, 1.0, clamp((weather.cvw_sky.x - 0.1) / 0.75, 0.0, 1.0));
    float deck = 0.55 + 0.45 * smoothstep(-0.25, 0.25, shape);
    float sheet = clamp((coverage - 0.5) * 2.0, 0.0, 1.0);
    float heaps = lerp(min(cover, 0.4) + max(cover - 0.4, 0.0) * 0.2, cover, sheet);
    float primary = lerp(heaps, deck, sheet);

    float2 cells = uv * weather.cvw_growth.w;
    float2 tiled = uv * weather.cvw_sky.w;
    float g = weather.cvw_cover.w;
    float p = cloud_vol_base.SampleLevel(float3(cells, weather.cvw_growth.x), 0).g;
    float m = cloud_vol_base.SampleLevel(float3(cells + float2(0.31, 0.57), weather.cvw_growth.y), 0).g;
    float h = cloud_vol_base.SampleLevel(float3(cells + float2(0.73, 0.19), weather.cvw_growth.z), 0).g;
    float low = weather.cvw_cover.z * centered(patchAt(tiled, 0), 0.5) + g * centered(p, weather.cvw_mean.x);
    float middle = generatedBand(patchAt(tiled, 0.37), m, weather.cvw_mean.y, g);
    float high = generatedBand(patchAt(tiled, 0.71), h, weather.cvw_mean.z, g);
    return float4(modulated(primary, low), modulated(weather.cvw_cover.x, middle),
                  modulated(weather.cvw_cover.y, high), detail);
}
