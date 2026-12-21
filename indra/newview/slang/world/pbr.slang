// SPDX-License-Identifier: GPL-3.0-or-later
import gbuffer;

struct PbrMaterial
{
    float4 clipPlane;
    float mirror_flag;
    float minimum_alpha;
    float metallicFactor;
    float roughnessFactor;
#if GBUFFER_EMISSIVE
    float3 emissiveColor;
#endif
};

[[vk::binding(0, 0)]] Sampler2D<float4> diffuseMap;
[[vk::binding(1, 0)]] Sampler2D<float4> bumpMap;
[[vk::binding(2, 0)]] Sampler2D<float4> specularMap;
#if GBUFFER_EMISSIVE
[[vk::binding(3, 0)]] Sampler2D<float4> emissiveMap;
#endif
[[vk::binding(6, 0)]] ConstantBuffer<PbrMaterial> material;

// Both colour textures carry sRGB values. The vertex tint and the packed
// occlusion, roughness and metallic channels are already linear.
float3 linearColour(float3 srgb)
{
    float3 low = srgb / 12.92;
    float3 high = pow((srgb + 0.055) / 1.055, float3(2.4));
    return select(srgb <= 0.04045, low, high);
}

[shader("fragment")]
GBuffer pbrSurface(
    [[vk::location(0)]] float3 vary_position : TEXCOORD0,
    [[vk::location(1)]] float4 vertex_color : TEXCOORD1,
    [[vk::location(2)]] float3 vary_normal : TEXCOORD2,
    [[vk::location(3)]] float3 vary_tangent : TEXCOORD3,
    [[vk::location(4)]] nointerpolation float vary_sign : TEXCOORD4,
    [[vk::location(5)]] float2 base_color_texcoord : TEXCOORD5,
    [[vk::location(6)]] float2 normal_texcoord : TEXCOORD6,
    [[vk::location(7)]] float2 metallic_roughness_texcoord : TEXCOORD7,
#if GBUFFER_EMISSIVE
    [[vk::location(8)]] float2 emissive_texcoord : TEXCOORD8,
#endif
    bool front : SV_IsFrontFace)
{
    mirrorClip(vary_position, material.mirror_flag, material.clipPlane);
    float4 base = diffuseMap.Sample(base_color_texcoord);
    base.rgb = linearColour(base.rgb);
    base *= vertex_color;
    // Opaque and masked draws share the viewer's cutoff, including equality.
    if (base.a < material.minimum_alpha)
        discard;

    float3 normal = tangentNormal(bumpMap.Sample(normal_texcoord).rgb,
                                  vary_normal, vary_tangent, vary_sign);
    normal *= front ? 1.0 : -1.0;
    float3 orm = specularMap.Sample(metallic_roughness_texcoord).rgb;
    orm.g *= material.roughnessFactor;
    orm.b *= material.metallicFactor;

    float3 emissive = float3(0);
#if GBUFFER_EMISSIVE
    emissive = material.emissiveColor * linearColour(emissiveMap.Sample(emissive_texcoord).rgb);
#endif
    return packGBuffer(float4(base.rgb, 0), float4(orm, 0), normal, 0, GBufferPbr, emissive);
}
