// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file alphaF.glsl
 *
 * $LicenseInfo:firstyear=2007&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2007, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

// Alpha surfaces use the same linked atmosphere, water, shadows and probes as
// the rest of the viewer. Keep those interfaces separate from material math.
void mirror(float3 p) { __intrinsic_asm "mirrorClip"; }
void water(float3 p) { __intrinsic_asm "waterClip"; }
float3 toLinear(float3 c) { __intrinsic_asm "srgb_to_linear"; }
float3 toSrgb(float3 c) { __intrinsic_asm "linear_to_srgb"; }
float shadowAt(float3 p, float3 n, float2 uv) { __intrinsic_asm "sampleDirectionalShadow"; }
float diffuseShadow(float amount, float shadow) { __intrinsic_asm "sunShadowedDiffuse"; }
float4 fog(float3 p, float3 additive, float3 atten, float4 c) { __intrinsic_asm "applySkyAndWaterFog"; }
void atmosphere(float3 p, float3 n, float3 light, out float3 sun, out float3 ambient,
                out float3 additive, out float3 atten) { __intrinsic_asm "calcAtmosphericVarsLinear"; }
void probes(inout float3 diffuse, inout float3 gloss, inout float3 env, float2 uv, float3 p,
            float3 n, float smooth, float strength, bool transparent, float3 ambient)
{
    __intrinsic_asm "sampleReflectionProbesLegacy";
}
int sampleMask(float opacity) { __intrinsic_asm "alpha_stochastic_mask"; }

struct Surface
{
    float minimum_alpha;
    int classic_mode;
    float3 primary_light_dir;
    float4 light_position[8];
    float3 light_direction[8];
    float4 light_attenuation[8];
    float3 light_diffuse[8];
};
[[vk::binding(0, 0)]] ConstantBuffer<Surface> surface;
#if AVATAR
[[vk::binding(1, 0)]] Sampler2D<float4> diffuseMap;
#else
[[vk::binding(1, 0)]] Sampler2D<float4> tex0;
[[vk::binding(2, 0)]] Sampler2D<float4> tex1;
[[vk::binding(3, 0)]] Sampler2D<float4> tex2;
[[vk::binding(4, 0)]] Sampler2D<float4> tex3;

float4 indexedDiffuse(float2 uv, int slot)
{
    if (slot == 0) return tex0.Sample(uv);
    if (slot == 1) return tex1.Sample(uv);
    if (slot == 2) return tex2.Sample(uv);
    if (slot == 3) return tex3.Sample(uv);
    return float4(1, 0, 1, 1);
}
#endif

float3 localLight(int i, float3 diffuse, float3 p, float3 n)
{
    // Match the adjusted radius sent before SL-14895. The fourth attenuation
    // component (ambient) was deliberately disabled for this material.
    float3 v = surface.light_position[i].xyz - p;
    float distance = length(v);
    float3 params = surface.light_attenuation[i].xyz;
    float radius = (12.0 * params.y - 9.0) / params.x;
    float3 result = 0;
    if (distance > 0 && radius > 0)
    {
        distance /= radius;
        v = normalize(v);
        float attenuation = clamp(1.0 - (distance - (1.0 - params.y)) / params.y, 0, 1);
        attenuation = attenuation * attenuation * 2.0;
        if (attenuation <= 0) return float3(0);
        float spot = max(dot(-surface.light_direction[i], v), params.z);
        float angular = max(0.0, spot * spot * dot(n, v));
        if (angular > 0)
        {
            float lit = clamp(angular * attenuation, 0, 1);
            result = lit * surface.light_diffuse[i] * diffuse;
        }
    }
    return max(result * (surface.classic_mode > 0 ? 0.9 : 1.0), 0);
}

// Each lamp contributes a separately rounded, ordered add. Turning all seven
// into a single expression changes final colour on software GL.
void accumulate(inout float3 sum, int slot, float3 diffuse, float3 p, float3 n)
{
    sum += localLight(slot, diffuse, p, n);
}

[shader("fragment")]
float4 alphaF(centroid float3 vary_fragcoord : TEXCOORD0,
              centroid float3 vary_position : TEXCOORD1,
              centroid float3 vary_norm : TEXCOORD2,
              centroid float2 vary_texcoord0 : TEXCOORD3
#if !AVATAR
              , centroid float4 vertex_color : COLOR0
              , nointerpolation int vary_texture_index : TEXCOORD4
#endif
#if STOCHASTIC
              , out uint mask : SV_Coverage
#endif
              ) : SV_Target
{
    __requirePrelude("void mirrorClip(vec3);");
    float3 p = vary_position;
    mirror(p);
#if !AVATAR
    __requirePrelude("void waterClip(vec3);");
    water(p);
#endif
    float2 uv = vary_fragcoord.xy / vary_fragcoord.z * 0.5 + 0.5;
    float3 n = vary_norm;
#if SUN
    __requirePrelude("float sampleDirectionalShadow(vec3, vec3, vec2);");
    float shadow = shadowAt(p, n, uv);
#else
    float shadow = 1;
#endif
#if AVATAR
    float4 base = diffuseMap.Sample(vary_texcoord0);
#else
    float4 base = indexedDiffuse(vary_texcoord0, vary_texture_index) * vertex_color;
#endif
    if (base.a < surface.minimum_alpha) discard;

#if STOCHASTIC
    // The motion collector substitutes alpha_motion_mask in this same entry.
    __requirePrelude("int alpha_stochastic_mask(float);");
    mask = uint(sampleMask(base.a));
    return float4(0, 0, 0, max(base.a, 0));
#else
#if IMPOSTOR
    float3 rgb = base.rgb;
#else
    __requirePrelude("vec3 srgb_to_linear(vec3);");
    __requirePrelude("vec3 linear_to_srgb(vec3);");
    __requirePrelude("float sunShadowedDiffuse(float, float);");
    __requirePrelude("vec4 applySkyAndWaterFog(vec3, vec3, vec3, vec4);");
    __requirePrelude("void calcAtmosphericVarsLinear(vec3, vec3, vec3, out vec3, out vec3, out vec3, out vec3);");
    __requirePrelude("void sampleReflectionProbesLegacy(inout vec3, inout vec3, inout vec3, vec2, vec3, vec3, float, float, bool, vec3);");
    float3 diffuse = toLinear(base.rgb);
    float3 light = surface.primary_light_dir;
    float3 sun, ambient, additive, atten;
    atmosphere(p, n, light, sun, ambient, additive, atten);
    bool classic = surface.classic_mode > 0;
    if (classic) sun *= 1.35;
    float3 rgb = ambient;
    float3 gloss = 0, env = 0;
    probes(rgb, gloss, env, uv, p, n, 0, 0, true, ambient);
    float incidence = clamp(dot(n, light), 0, 1);
    if (classic)
    {
        float3 direct = float3(diffuseShadow(pow(incidence, 1.2), shadow));
        rgb = toLinear(rgb * 0.9 + toSrgb(direct) * sun * 0.7);
    }
    else
    {
        rgb += diffuseShadow(incidence, shadow) * sun;
    }
    rgb *= diffuse;
    float3 local = 0;
    $for (k in Range(1, 8)) accumulate(local, k, diffuse, p, n);
    rgb = fog(p, additive, atten, float4(rgb + local, base.a)).rgb;
#endif
#if HUD
    rgb = toSrgb(rgb);
#else
    if (surface.classic_mode > 0) rgb *= 1.1;
#endif
    return max(float4(rgb, base.a), 0);
#endif
}
