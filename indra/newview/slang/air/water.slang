// SPDX-License-Identifier: GPL-3.0-or-later
// Keep existing links to the G-buffer, probes and the selected shadow
// receiver. The water material owns only its waves, optics and coverage.
__target_intrinsic(glsl, "getDepth")
float sampleDepth(float2 uv);
__target_intrinsic(glsl, "getPositionWithDepth")
float4 atDepth(float2 uv, float depth);
__target_intrinsic(glsl, "getPositionWithNDC")
float3 atNDC(float3 ndc);
__target_intrinsic(glsl, "getNorm")
float4 normalAt(float2 uv);
__target_intrinsic(glsl, "calcAtmosphericVarsLinear")
void airLight(float3 eye, float3 direction, float3 source, out float3 direct, out float3 ambient,
              out float3 additive, out float3 transmission);
__target_intrinsic(glsl, "srgb_to_linear")
float3 decode(float3 value);
__target_intrinsic(glsl, "mirrorClip")
void mirror(float3 eye);
__target_intrinsic(glsl, "getWaterFogView")
float4 fogAt(float3 eye);
__target_intrinsic(glsl, "applyWaterFogViewLinear")
float4 fogAbove(float3 eye, float4 value);
__target_intrinsic(glsl, "applyWaterFogViewLinearNoClip")
float4 fogBelow(float3 eye, float4 value);
__target_intrinsic(glsl, "sampleDirectionalShadow")
float visibility(float3 eye, float3 n, float2 uv);
__target_intrinsic(glsl, "sampleReflectionProbesWater")
void probes(inout float3 diffuse, inout float3 reflection, float2 uv, float3 eye, float3 n,
            float gloss, float3 ambient);
__target_intrinsic(glsl, "calcDiffuseSpecular")
void material(float3 color, float metal, inout float3 diffuse, inout float3 reflection);
__target_intrinsic(glsl, "pbrPunctual")
void specularLight(float3 diffuse, float3 reflection, float roughness, float metal, float3 n, float3 v,
                   float3 l, out float ndotl, out float3 scattered, out float3 reflected);

struct Ocean
{
    float3 primary_light_dir;
    float4 waterPlane;
    float sky_hdr_scale;
    int above_water;
    float refScale;
    float3 waterFogColorLinear;
    float blend_factor;
    float3 lightDir;
    float3 specular;
    float blurMultiplier;
    float3 normScale;
    float fresnelScale;
    float fresnelOffset;
};
[[vk::binding(5, 0)]] ConstantBuffer<Ocean> ocean;
[[vk::binding(1, 0)]] Sampler2D<float4> exclusionTex;
[[vk::binding(2, 0)]] Sampler2D<float4> bumpMap;
[[vk::binding(3, 0)]] Sampler2D<float4> bumpMap2;
[[vk::binding(4, 0)]] Sampler2D<float4> screenTex;
[[vk::binding(6, 0)]] Sampler2D<float4> depthMap;

[shader("fragment")]
float4 hazeF(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    float depth = sampleDepth(vary_fragcoord);
    float3 eye = atDepth(vary_fragcoord, depth).xyz;
    float3 sun, ambient, additive, attenuation;
    airLight(eye, normalAt(vary_fragcoord).xyz, ocean.primary_light_dir, sun, ambient, additive, attenuation);
    if (depth >= 1.0) discard;
    if (ocean.waterPlane.w > 0.0 || dot(eye, ocean.waterPlane.xyz) + ocean.waterPlane.w > 0.0)
        return max(float4(decode(additive * 2.0) * ocean.sky_hdr_scale, attenuation.r), 0.0);
    return float4(0, 0, 0, 1);
}

[shader("fragment")]
float4 waterHazeF(float4 vary_fragcoord : TEXCOORD0) : SV_Target
{
    float2 uv = vary_fragcoord.xy / vary_fragcoord.w * 0.5 + 0.5;
    float depth = sampleDepth(uv);
    float mask = exclusionTex.Sample(uv).r;
    if (ocean.above_water > 0)
    {
        if (mask < 1.0) discard;
        if (vary_fragcoord.z / vary_fragcoord.w * 0.5 + 0.5 > depth) discard;
    }
    float4 value = fogAt(atDepth(uv, depth).xyz);
    value.a = max(pow(value.a, 1.7), 0.0);
    return max(value, 0.0);
}

[shader("fragment")]
float4 underWaterF(float4 refCoord : TEXCOORD0, float4 littleWave : TEXCOORD1, float4 view : TEXCOORD2,
                   float3 vary_position : TEXCOORD3) : SV_Target
{
    mirror(vary_position);
#ifdef TRANSPARENT_WATER
    float2 uv = refCoord.xy / refCoord.z * 0.5 + 0.5;
    float mask = exclusionTex.Sample(uv).r;
    float3 a = bumpMap.Sample(float2(refCoord.w, view.w)).xyz * 2.0 - 1.0;
    float3 b = bumpMap.Sample(littleWave.xy).xyz * 2.0 - 1.0;
    float3 c = bumpMap.Sample(littleWave.zw).xyz * 2.0 - 1.0;
    float2 displaced = uv + normalize(a + b + c).xy * ocean.refScale;
    float4 sample = screenTex.Sample(lerp(uv, displaced, mask));
#else
    float4 sample = float4(ocean.waterFogColorLinear, 0);
#endif
    return max(fogBelow(vary_position, sample), 0.0);
}

float3 wave(float2 uv)
{
    float3 first = bumpMap.Sample(uv).xyz * 2.0 - 1.0;
    float3 second = bumpMap2.Sample(uv).xyz * 2.0 - 1.0;
    return lerp(first, second, ocean.blend_factor);
}

float3 orient(float3 direction, float3 t, float3 b, float3 n)
{
    return normalize(direction.x * t + direction.y * b + direction.z * n);
}

float2 fresnel(float3 eye, float3 a, float3 b, float3 c, float3 combined)
{
    float3 alignment = float3(dot(eye, a), dot(eye, (b + c) * 0.5), dot(eye, c));
    float3 weight = max(0.0, alignment * ocean.fresnelScale + ocean.fresnelOffset);
    weight *= weight;
    return max(0.0, float2(weight.x + weight.y + weight.z, dot(eye, combined) * ocean.fresnelScale + ocean.fresnelOffset));
}

[shader("fragment")]
float4 waterF(float4 refCoord : TEXCOORD0, float4 littleWave : TEXCOORD1, float4 view : TEXCOORD2,
              float3 vary_position : TEXCOORD3, float3 vary_normal : TEXCOORD4, float3 vary_tangent : TEXCOORD5,
              float3 vary_light_dir : TEXCOORD6) : SV_Target
{
    mirror(vary_position);
    float3 tangent = vary_tangent, upAxis = vary_normal, across = cross(upAxis, tangent);
    float3 eye = vary_position;
    float3 ray = normalize(eye);
    float dist = length(eye);
    float3 a = wave(float2(refCoord.w, view.w));
    float3 b = wave(littleWave.xy);
    float3 c = wave(littleWave.zw);
    float3 combined = (a + b * 0.4 + c * 0.6) * 0.5;
    float3 direct, ambient, additive, attenuation;
    airLight(eye, combined, vary_light_dir, direct, ambient, additive, attenuation);
    float2 reflection = fresnel(normalize(view.xyz), a, b, c, combined);
    float3 up = orient(float3(0, 0, 1), tangent, across, upAxis);
    float alignment = clamp(-dot(ray, up) * 2.0, 0.0, 1.0);
    float3 surface = combined * ocean.normScale;
    surface.z *= 2.0;
    float3 probeNormal = orient(normalize(surface), tangent, across, upAxis);
    float3 n = orient(normalize(combined), tangent, across, upAxis);
    float2 uv = refCoord.xy / refCoord.z * 0.5 + 0.5;
    float2 warped = uv + (combined * 3.0).xy * ocean.refScale / max(sqrt(dist), 1.0) * 2.0;
    warped = clamp(warped, 0.0, 0.999);
    float mask = exclusionTex.Sample(uv).r;
#ifdef HAS_SUN_SHADOW
    float shadow = visibility(eye, n, uv);
#else
    float shadow = 1.0;
#endif
#ifdef TRANSPARENT_WATER
    float fade = 1;
#ifdef SHORELINE_FADE
    float startDepth = depthMap.Sample(uv).r;
    float3 start = atNDC(float3(uv * 2.0 - 1.0, startDepth * 2.0 - 1.0));
    fade = clamp((eye.z - start.z) / 10.0, 0.0, 1.0);
#endif
    fade *= mask;
    warped = lerp(uv, warped, min(1.0, fade * 10.0));
    float depth = depthMap.Sample(warped).r;
    float3 refracted = atNDC(float3(warped * 2.0 - 1.0, depth * 2.0 - 1.0));
    if (eye.z < refracted.z - 0.05) warped = uv;
    float4 background = screenTex.Sample(warped);
#else
    float fade = 1;
    float4 background = fogAbove(ray * 2048.0, float4(1));
    if (mask < 1.0) discard;
#endif
    float3 irradiance = 0, radiance = 0;
    probes(irradiance, radiance, warped, eye, probeNormal, 1.0 - ocean.blurMultiplier, ambient);
    float3 base = 0, glossy = 0;
    material(decode(ocean.specular), 1.0, base, glossy);
    float3 l = orient(ocean.lightDir, tangent, across, upAxis);
    float3 bent = normalize(n + up * max(dist, 32.0) / 32.0 * (1.0 - alignment));
    float3 scattered, reflected;
    float ndotl;
    specularLight(base, glossy, ocean.blurMultiplier, 1.0, bent, -normalize(eye), normalize(l),
                  ndotl, scattered, reflected);
    float3 punctual = clamp(ndotl * (scattered + reflected), 0.0, 10.0) * direct * shadow * attenuation;
    float3 color = lerp(background.rgb, radiance * reflection.y, min(1.0, reflection.x)) + punctual;
    color = lerp(background.rgb, color, min(1.0, fade * 60.0));
    float alpha = min(max(max(punctual.r, punctual.g), punctual.b), 0.0);
    return min(1.0, max(float4(color, alpha * mask), 0.0));
}

// The original class-one diagnostic fallback is deliberately visible.
[shader("fragment")]
float4 waterFallbackF() : SV_Target
{
    return float4(1, 0, 1, 1);
}
