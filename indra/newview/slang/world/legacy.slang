// SPDX-License-Identifier: GPL-3.0-or-later
import gbuffer;

// Diffuse mode 1 belongs to the forward transparency pass.
#if GBUFFER_MODE != 0 && GBUFFER_MODE != 2 && GBUFFER_MODE != 3
#error Unsupported legacy G-buffer diffuse mode
#endif

struct LegacyMaterial
{
    float4 clipPlane;
    float4 specular_color;
    float mirror_flag;
    float emissive_brightness;
    float env_intensity;
#if GBUFFER_MODE == 2
    float minimum_alpha;
#endif
};

[[vk::binding(6, 0)]] ConstantBuffer<LegacyMaterial> material;
[[vk::binding(0, 0)]] Sampler2D<float4> diffuseMap;
#if GBUFFER_NORMAL
[[vk::binding(1, 0)]] Sampler2D<float4> bumpMap;
#endif
#if GBUFFER_SPECULAR
[[vk::binding(2, 0)]] Sampler2D<float4> specularMap;
#endif

// The three map alphas have different roles. Diffuse carries either a
// cutout mask or an emissive weight, independent of vertex opacity.
float legacyEmission(float alpha, float brightness)
{
    return GBUFFER_MODE == 3 ? max(alpha, brightness) : brightness;
}

[shader("fragment")]
GBuffer legacySurface(
    [[vk::location(0)]] centroid float3 vary_position : TEXCOORD0,
    [[vk::location(1)]] centroid float4 vertex_color : TEXCOORD1,
    [[vk::location(2)]] centroid float3 vary_normal : TEXCOORD2,
    [[vk::location(3)]] centroid float2 vary_texcoord0 : TEXCOORD3,
#if GBUFFER_NORMAL
    [[vk::location(4)]] centroid float3 vary_tangent : TEXCOORD4,
    [[vk::location(5)]] nointerpolation float vary_sign : TEXCOORD5,
    [[vk::location(6)]] centroid float2 vary_texcoord1 : TEXCOORD6,
#endif
#if GBUFFER_SPECULAR
    [[vk::location(4 + 3 * GBUFFER_NORMAL)]] centroid float2 vary_texcoord2 : TEXCOORD7,
#endif
)
{
    mirrorClip(vary_position, material.mirror_flag, material.clipPlane);
    float4 diffuse = diffuseMap.Sample(vary_texcoord0);
#if GBUFFER_MODE == 2
    // Half a quantization step prevents acne at 8-bit mask boundaries.
    if (diffuse.a < material.minimum_alpha - 1.0 / 512.0)
        discard;
#endif

    float4 specular = material.specular_color;
    float environment = material.env_intensity;
#if GBUFFER_SPECULAR
    float4 reflection = specularMap.Sample(vary_texcoord2);
    specular.rgb *= reflection.rgb;
    environment *= reflection.a;
#endif

#if GBUFFER_NORMAL
    float4 bump = bumpMap.Sample(vary_texcoord1);
    specular.a *= bump.a;
    float3 normal = tangentNormal(bump.rgb, vary_normal, vary_tangent, vary_sign);
#else
    float3 normal = normalize(vary_normal);
#endif

    // Unlike PBR the legacy diffuse target stores sRGB and emission in A.
    float4 color = float4(diffuse.rgb * vertex_color.rgb,
                          legacyEmission(diffuse.a, material.emissive_brightness));
    return packGBuffer(color, specular, normal, environment, GBufferAtmos, float3(0));
}
