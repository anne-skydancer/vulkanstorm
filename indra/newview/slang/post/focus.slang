// SPDX-License-Identifier: GPL-3.0-or-later
// The signed focus radius is carried through the half-resolution image's alpha.
struct Lens
{
    float4x4 inv_proj;
    float2 screen_res;
    float max_cof;
    float res_scale;
    float focal_distance;
    float blur_constant;
    float tan_pixel_angle;
    float magnification;
    float dof_width;
    float dof_height;
};
[[vk::binding(0, 0)]] ConstantBuffer<Lens> lens;
[[vk::binding(1, 0)]] Sampler2D<float4> diffuseRect;
[[vk::binding(2, 0)]] Sampler2D<float> depthMap;
[[vk::binding(3, 0)]] Sampler2D<float4> lightMap;

float3 clampLight(float3 value)
{
    float3 finite = select(isinf(value), float3(1), value);
    return clamp(select(isnan(finite), float3(0), finite), 0, 11.2);
}

[shader("fragment")]
float4 cofF(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    float depth = depthMap.Sample(vary_fragcoord);
    float4 eye = mul(float4(0, 0, depth * 2 - 1, 1), lens.inv_proj);
    float z = eye.z / eye.w;
    float radius = (z - lens.focal_distance) / (-z) * lens.blur_constant;
    radius /= lens.magnification;
    radius /= lens.tan_pixel_angle * (-lens.focal_distance);
    radius *= 1.414;
    radius = max(min(radius, lens.max_cof), -lens.max_cof);
    float3 color = diffuseRect.Sample(vary_fragcoord).rgb;
    return float4(color, radius / lens.max_cof * 0.5 + 0.5);
}

[shader("fragment")]
float4 postDeferredF(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    float4 sum = diffuseRect.Sample(vary_fragcoord);
    float weight = 1;
    float signedRadius = (sum.a * 2 - 1) * lens.max_cof;
    for (float radius = abs(signedRadius); radius > 0.5; radius -= 1)
    {
        int taps = int(max(1.0, radius * 3.7));
        for (int i = 0; i < taps; ++i)
        {
            float theta = radius + float(i * 2) * 3.141592653589793 / float(taps);
            float2 offset = float2(radius * sin(theta), radius * cos(theta)) / lens.screen_res;
            float4 value = diffuseRect.Sample(vary_fragcoord + offset);
            // Only a far-side centre rejects a sample outside its own blur circle.
            if (signedRadius > 0.5 || abs(value.a * 2 - 1) * lens.max_cof > radius)
            {
                float gain = 0.25 + (value.r + value.g + value.b);
                sum += gain * value;
                weight += gain;
            }
        }
    }
    sum /= weight;
    return float4(clampLight(sum.rgb), sum.a);
}

[shader("fragment")]
float4 dofCombineF(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    float2 limit = float2(lens.dof_width, lens.dof_height);
    float4 blur = diffuseRect.Sample(min(vary_fragcoord * lens.res_scale, limit));
    float4 color = lightMap.Sample(vary_fragcoord);
    float radius = abs(color.a * 2 - 1) * lens.max_cof;
    float ratio = min(radius * lens.res_scale * lens.res_scale, 1.0);
    if (ratio > 0.25 && ratio < 0.75)
    {
        float d = ratio / lens.res_scale;
        float4 neighbours = lightMap.Sample(vary_fragcoord + float2(d, d) / lens.screen_res);
        neighbours += lightMap.Sample(vary_fragcoord + float2(-d, d) / lens.screen_res);
        neighbours += lightMap.Sample(vary_fragcoord + float2(d, -d) / lens.screen_res);
        neighbours += lightMap.Sample(vary_fragcoord + float2(-d, -d) / lens.screen_res);
        color = lerp(color, neighbours * 0.25, ratio);
    }
    return lerp(color, blur, ratio);
}

float hash2(float2 p)
{
    return frac(1e4 * sin(17.0 * p.x + p.y * 0.1) * (0.1 + abs(sin(p.y * 13.0 + p.x))));
}

float cellNoise(float2 location)
{
    float2 p = floor(location);
    float2 t = frac(location);
    float a = hash2(p), b = hash2(p + float2(1, 0));
    float c = hash2(p + float2(0, 1)), d = hash2(p + 1);
    float2 mix = t * t * (3 - 2 * t);
    return lerp(a, b, mix.x) + (c - a) * mix.y * (1 - mix.x) + (d - b) * mix.x * mix.y;
}

[shader("fragment")]
float4 postDeferredNoDoFF(float2 vary_fragcoord : TEXCOORD0, out float depth : SV_Depth) : SV_Target
{
    float4 color = diffuseRect.Sample(vary_fragcoord);
#ifdef HAS_NOISE
    float2 pixel = vary_fragcoord * lens.screen_res * 4;
    float3 seed = (color.rgb + 1) * float3(pixel, pixel.x + pixel.y);
    color.rgb += float3(cellNoise(seed.rg), cellNoise(seed.gb), cellNoise(seed.rb)) * 0.003;
#endif
    depth = depthMap.Sample(vary_fragcoord);
    return float4(clampLight(color.rgb), color.a);
}
