// SPDX-License-Identifier: GPL-3.0-or-later
#include "dome.slang"

struct Discs
{
    float3 moon_dir;
    float moon_brightness;
    float blend_factor;
    float custom_alpha;
};
[[vk::binding(5, 0)]] ConstantBuffer<Discs> sky;
[[vk::binding(1, 0)]] Sampler2D<float4> diffuseMap;
[[vk::binding(2, 0)]] Sampler2D<float4> altDiffuseMap;

[shader("fragment")]
SkySurface moonF(float2 vary_texcoord0 : TEXCOORD0)
{
    float z = sky.moon_dir.z;
    float fade = z > 0 ? clamp(z * z * 4.0, 0.0, 1.0) : 1.0;
    float4 texel = diffuseMap.Sample(vary_texcoord0);
    // A discarded lunar corner must leave the background stars visible.
    if (texel.a <= 2.0 / 255.0) discard;
    return packSky(float4(texel.rgb * sky.moon_brightness, texel.a * fade), 0);
}

[shader("fragment")]
SkySurface sunDiscF(float2 vary_texcoord0 : TEXCOORD0)
{
    float4 a = diffuseMap.Sample(vary_texcoord0);
    float4 b = altDiffuseMap.Sample(vary_texcoord0);
    return packSky(lerp(a, b, sky.blend_factor), 1);
}

[shader("fragment")]
SkySurface starsF(float2 vary_texcoord0 : TEXCOORD0, float2 screenpos : TEXCOORD1, float4 vertex_color : COLOR)
{
    float4 texel = diffuseMap.Sample(vary_texcoord0);
    float4 color = lerp(texel, texel, sky.blend_factor);
    float flicker = abs(frac(screenpos.x + screenpos.y));
    float fade = smoothstep(0.0, 0.9, sky.custom_alpha);
    return packSky(float4(color.rgb * vertex_color.rgb, color.a * fade * 32.0 * flicker), 1);
}
