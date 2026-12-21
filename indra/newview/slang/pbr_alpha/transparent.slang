// SPDX-License-Identifier: GPL-3.0-or-later
// PBR blend for world and HUD surfaces. Linked operations name the same
// viewer services for every material. In the motion link the coverage
// service is redirected by name. Its returned sample bits still apply.
__target_intrinsic(glsl, "srgb_to_linear")
float3 decode(float3 value);
__target_intrinsic(glsl, "linear_to_srgb")
float3 encode(float3 value);
__target_intrinsic(glsl, "mirrorClip")
void clipMirror(float3 p);
__target_intrinsic(glsl, "waterClip")
void clipWater(float3 p);
__target_intrinsic(glsl, "alpha_stochastic_mask")
int coverage(float opacity);
__target_intrinsic(glsl, "calcAtmosphericVarsLinear")
void atmosphere(float3 p, float3 normal, float3 sun,
                out float3 direct, out float3 ambient, out float3 additive, out float3 transmission);
__target_intrinsic(glsl, "sampleDirectionalShadow")
float visibility(float3 p, float3 normal, float2 uv);
__target_intrinsic(glsl, "sampleReflectionProbes")
void environment(inout float3 diffuse, inout float3 glossy, float2 uv, float3 p, float3 n,
                 float smoothness, bool transparent, float3 ambient);
__target_intrinsic(glsl, "calcDiffuseSpecular")
void separate(float3 base, float metal, inout float3 diffuse, inout float3 specular);
__target_intrinsic(glsl, "pbrBaseLight")
float3 illuminate(float3 diffuse, float3 specular, float metal, float3 v, float3 n, float roughness,
                  float3 source, float3 direct, float shadow, float3 glossy, float3 irradiance,
                  float3 emission, float occlusion, float3 additive, float3 transmission);
__target_intrinsic(glsl, "pbrCalcPointLightOrSpotLight")
float3 lamp(float3 diffuse, float3 specular, float roughness, float metal, float3 n, float3 p, float3 v,
            float3 source, float3 direction, float3 color, float size, float falloff, float point, float ambiance);
__target_intrinsic(glsl, "applySkyAndWaterFog")
float4 fog(float3 p, float3 additive, float3 attenuation, float4 value);

struct Surface
{
    float minimum_alpha;
    float3 emissiveColor;
    float roughnessFactor;
    float metallicFactor;
    int classic_mode;
    float3 primary_light_dir;
    float4 light_position[8];
    float3 light_direction[8];
    float4 light_attenuation[8];
    float3 light_diffuse[8];
    float2 light_deferred_attenuation[8];
};
[[vk::binding(0, 0)]] ConstantBuffer<Surface> draw;
[[vk::binding(1, 0)]] Sampler2D<float4> diffuseMap;
[[vk::binding(2, 0)]] Sampler2D<float4> bumpMap;
[[vk::binding(3, 0)]] Sampler2D<float4> emissiveMap;
[[vk::binding(4, 0)]] Sampler2D<float4> specularMap;

float3 orientation(float3 normal, float3 tangent, float handedness, float3 sampleValue, bool front)
{
    float3 bitangent = handedness * cross(normal, tangent);
    float3 n = normalize(sampleValue.x * tangent + sampleValue.y * bitangent + sampleValue.z * normal);
    return n * (front ? 1.0 : -1.0);
}

[shader("fragment")]
float4 pbralphaF(centroid float2 base_color_texcoord : TEXCOORD0,
                 centroid float2 emissive_texcoord : TEXCOORD1, centroid float4 vertex_color : COLOR,
#ifndef IS_HUD
                 centroid float3 vary_position : TEXCOORD2, centroid float3 vary_fragcoord : TEXCOORD3,
                 centroid float2 normal_texcoord : TEXCOORD4, centroid float2 metallic_roughness_texcoord : TEXCOORD5,
                 centroid float3 vary_normal : TEXCOORD6, centroid float3 vary_tangent : TEXCOORD7,
                 nointerpolation float vary_sign : TEXCOORD8,
#ifdef ALPHA_STOCHASTIC
                 out uint mask : SV_Coverage,
#endif
#endif
                 bool front : SV_IsFrontFace) : SV_Target
{
#ifndef IS_HUD
    clipMirror(vary_position);
    clipWater(vary_position);
#endif
    float4 texel = diffuseMap.Sample(base_color_texcoord);
#ifdef HAS_ALPHA_MASK
    // A material cutoff is defined on the texture, before vertex tint.
    if (texel.a < draw.minimum_alpha) discard;
#endif
    float opacity = texel.a * vertex_color.a;
#if defined(ALPHA_STOCHASTIC) && !defined(IS_HUD)
    mask = uint(coverage(opacity));
    return float4(0, 0, 0, max(opacity, 0.0));
#else
    float3 base = vertex_color.rgb * decode(texel.rgb);
    float3 emitted = draw.emissiveColor * decode(emissiveMap.Sample(emissive_texcoord).rgb);
#ifdef IS_HUD
    return max(float4(encode(base + emitted), opacity), 0.0);
#else
    float3 p = vary_position;
    float3 n = orientation(vary_normal, vary_tangent, vary_sign, bumpMap.Sample(normal_texcoord).xyz * 2.0 - 1.0, front);
    float3 direct, ambient, additive, attenuation;
    atmosphere(p, n, draw.primary_light_dir, direct, ambient, additive, attenuation);
    if (draw.classic_mode > 0) direct *= 1.35;
    float shadow = 1;
#ifdef HAS_SUN_SHADOW
    float2 uv = vary_fragcoord.xy / vary_fragcoord.z * 0.5 + 0.5;
    shadow = visibility(p, n, uv);
#endif

    float3 orm = specularMap.Sample(metallic_roughness_texcoord).rgb;
    float roughness = orm.g * draw.roughnessFactor;
    float metal = orm.b * draw.metallicFactor;
    float3 diffuseSky = ambient;
    float3 glossySky = 0;
    environment(diffuseSky, glossySky, p.xy * 0.5 + 0.5, p, n, 1.0 - roughness, true, ambient);
    float3 diffuse = 0;
    float3 specular = 0;
    separate(base, metal, diffuse, specular);
    float3 v = -normalize(p);
    float3 color = illuminate(diffuse, specular, metal, v, n, roughness, draw.primary_light_dir,
                              direct, shadow, glossySky, diffuseSky, emitted, orm.r, additive, attenuation);

    // Slot zero is the directional source. Accumulate local contributions
    // separately, preserving order and the original frame's rounding.
    float3 local = 0;
    [ForceUnroll]
    for (int i = 1; i < 8; ++i)
    {
        float2 falloff = draw.light_deferred_attenuation[i];
        float4 shape = draw.light_attenuation[i];
        local += lamp(diffuse, specular, roughness, metal, n, p, v, draw.light_position[i].xyz,
                      draw.light_direction[i], draw.light_diffuse[i], falloff.x, falloff.y, shape.z, shape.w);
    }
    color += local;
    color = fog(p, additive, attenuation, float4(color, 1)).rgb;
    return max(float4(color * (draw.classic_mode > 0 ? 1.1 : 1.0), opacity), 0.0);
#endif
#endif
}
