// SPDX-License-Identifier: GPL-3.0-or-later
import gbuffer;

// 0 diffuse, 1 mask, 2 mask without vertex colour, 3 bump,
// 4 indexed diffuse, 5 indexed mask. Only the indexed pair needs a slot.
#if GBUFFER_SIMPLE < 0 || GBUFFER_SIMPLE > 5
#error Unsupported simple G-buffer layout
#endif

struct SimpleMaterial
{
#if GBUFFER_SIMPLE != 2
    float4 clipPlane;
    float mirror_flag;
#endif
#if GBUFFER_SIMPLE != 0 && GBUFFER_SIMPLE != 4
    float minimum_alpha;
#endif
};

[[vk::binding(6, 0)]] ConstantBuffer<SimpleMaterial> material;
#if GBUFFER_SIMPLE >= 4
[[vk::binding(0, 0)]] Sampler2D<float4> tex0;
[[vk::binding(1, 0)]] Sampler2D<float4> tex1;
[[vk::binding(2, 0)]] Sampler2D<float4> tex2;
[[vk::binding(3, 0)]] Sampler2D<float4> tex3;

// A flat index may vary between triangles in one draw. Keep the driver's
// four separate sampler accesses and the viewer's invalid-slot colour.
float4 indexedDiffuse(float2 uv, int slot)
{
    if (slot == 0) return tex0.Sample(uv);
    if (slot == 1) return tex1.Sample(uv);
    if (slot == 2) return tex2.Sample(uv);
    if (slot == 3) return tex3.Sample(uv);
    return float4(1, 0, 1, 1);
}
#else
[[vk::binding(0, 0)]] Sampler2D<float4> diffuseMap;
#if GBUFFER_SIMPLE == 3
[[vk::binding(1, 0)]] Sampler2D<float4> bumpMap;
#endif
#endif

[shader("fragment")]
GBuffer simpleSurface(
    [[vk::location(0)]] float2 vary_texcoord0 : TEXCOORD0,
#if GBUFFER_SIMPLE == 3
    [[vk::location(1)]] float3 vary_mat0 : TEXCOORD1,
#else
    [[vk::location(1)]] float3 vary_normal : TEXCOORD1,
#endif
#if GBUFFER_SIMPLE != 2
    [[vk::location(2)]] float3 vary_position : TEXCOORD2,
    [[vk::location(3)]] float4 vertex_color : TEXCOORD3,
#endif
#if GBUFFER_SIMPLE == 3
    [[vk::location(4)]] float3 vary_mat1 : TEXCOORD4,
    [[vk::location(5)]] float3 vary_mat2 : TEXCOORD5,
#elif GBUFFER_SIMPLE >= 4
    [[vk::location(4)]] nointerpolation int vary_texture_index : TEXCOORD4,
#endif
)
{
#if GBUFFER_SIMPLE != 2
    mirrorClip(vary_position, material.mirror_flag, material.clipPlane);
#endif
#if GBUFFER_SIMPLE >= 4
    float4 albedo = indexedDiffuse(vary_texcoord0, vary_texture_index);
#else
    float4 albedo = diffuseMap.Sample(vary_texcoord0);
#endif

    // Only the two tinted mask variants consume vertex alpha as opacity.
    // Bump tests raw texture alpha and stores vertex alpha as shininess.
    float gloss = 0.0;
#if GBUFFER_SIMPLE != 2
    albedo.rgb *= vertex_color.rgb;
    if (GBUFFER_SIMPLE == 1 || GBUFFER_SIMPLE == 5)
        albedo.a *= vertex_color.a;
    else
        gloss = vertex_color.a;
#endif
#if GBUFFER_SIMPLE != 0 && GBUFFER_SIMPLE != 4
    if (albedo.a < material.minimum_alpha)
        discard;
#endif

#if GBUFFER_SIMPLE == 3
    float3 local = bumpMap.Sample(vary_texcoord0).rgb * 2.0 - 1.0;
    float3 normal = float3(dot(local, vary_mat0), dot(local, vary_mat1), dot(local, vary_mat2));
#else
    float3 normal = vary_normal;
#endif
    return packGBufferRaw(float4(albedo.rgb, 0), float4(gloss), normalize(normal),
                          gloss, GBufferAtmos, float3(0));
}
