// SPDX-License-Identifier: GPL-3.0-or-later
#include "screen.slang"

// Class 3 reads the same decoded G-buffer and BRDF implementations as
// the rest of the deferred viewer. Keep these functions separately linked.
struct GBufferInfo
{
    float4 albedo, specular;
    float3 normal;
    float4 emissive;
    float gbufferFlag, envIntensity;
};

GBufferInfo surfaceAt(float2 uv) { __intrinsic_asm "getGBuffer"; }
float2 screenCoord(float4 clip) { __intrinsic_asm "getScreenCoord"; }
float3 toLinear(float3 c) { __intrinsic_asm "srgb_to_linear"; }
float attenuation(float d, float f) { __intrinsic_asm "calcLegacyDistanceAttenuation"; }
bool hasPBR(float flag) { __intrinsic_asm "GET_GBUFFER_FLAG($0, GBUFFER_FLAG_HAS_PBR)"; }
void halfVectors(float3 lv, float3 n, float3 v, out float3 h, out float3 l,
                 out float nh, out float nl, out float nv, out float vh, out float dist)
{
    __intrinsic_asm "calcHalfVectors";
}
void punctual(float3 diffuse, float3 specular, float roughness, float metallic,
              float3 n, float3 v, float3 l, out float nl, out float3 diffuseTerm, out float3 specularTerm)
{
    __intrinsic_asm "pbrPunctual";
}
Visibility shadowAt(float3 p, float3 n, float2 uv) { __intrinsic_asm "sampleProjectorShadow"; }

void directInterface()
{
    __requirePrelude("GBufferInfo getGBuffer(vec2);");
    __requirePrelude("vec4 getPosition(vec2);");
    __requirePrelude("vec2 getScreenCoord(vec4);");
    __requirePrelude("vec3 srgb_to_linear(vec3);");
    __requirePrelude("float calcLegacyDistanceAttenuation(float, float);");
    __requirePrelude("void calcHalfVectors(vec3, vec3, vec3, out vec3, out vec3, out float, out float, out float, out float, out float);");
    __requirePrelude("void pbrPunctual(vec3, vec3, float, float, vec3, vec3, vec3, out float, out vec3, out vec3);");
#if PACKET
    __requirePrelude("vec3 sampleProjectorShadow(vec3, vec3, vec2);");
#elif !SCALAR || POOL
    __requirePrelude("float sampleProjectorShadow(vec3, vec3, vec2);");
#endif
}

cbuffer Direct
{
#if PACKET
    float4 lampData[352];
#elif defined(MULTIPLE)
    // The viewer's LIGHT_COUNT specialization sets both extents and loop bounds.
    float4 light[16];
    float4 light_col[16];
    float far_z;
#else
    float3 color;
    float falloff;
    float size;
#if !SCALAR || defined(PROJECTOR)
    int proj_shadow_idx;
#endif
#ifdef PROJECTOR
    float4x4 proj_mat;
    float3 proj_p;
    float3 proj_n;
    float proj_focus;
    float3 proj_origin;
    float proj_range;
    float proj_lod;
    float proj_ambiance;
#if FULLSCREEN
    float3 center;
#endif
#if !POOL
    float shadow_fade;
#endif
#endif
#endif
    int classic_mode;
};

Sampler2D lightFunc;

float highlight(float nh, float nl, float nv, float vh, float gloss)
{
    float fresnel = pow(1 - vh, 5) * .4 + .5;
    float denom = 2 * nh;
    float geometry = max(0., min(denom * nv / vh, denom * nl / vh));
    return fresnel * lightFunc.Sample(float2(nh, gloss)).r * geometry / (nh * nl);
}

#if PACKET && defined(PROJECTOR)
[ForceInline]
#endif
float3 pbrTerm(float3 base, float4 spec, float3 n, float3 v, float3 l, inout float nl)
{
    float3 f0 = .04;
    float3 diffuse = base * (1 - f0);
    diffuse *= 1 - spec.b;
    float3 reflected = lerp(f0, base, spec.b);
    float3 d, s;
    punctual(diffuse, reflected, spec.g, spec.b, n, v, l, nl, d, s);
    return clamp(nl * (d + s), 0., 10.);
}
