// SPDX-License-Identifier: GPL-3.0-or-later
// Each independently linked library keeps the display's existing ABI.
struct AirLighting
{
    float scene_light_strength;
    float sky_hdr_scale;
    float4 waterPlane;
    float4 waterFogColor;
    float waterFogDensity;
    float waterFogKS;
};
[[vk::binding(5, 0)]] ConstantBuffer<AirLighting> air;
static float3 vary_AdditiveColor;
static float3 vary_AtmosAttenuation;

__target_intrinsic(glsl, "srgb_to_linear")
float3 decode(float3 value);

float3 getSunlitColor() { return 0; }
float3 getAmblitColor() { return 0; }
float3 getAdditiveColor() { return vary_AdditiveColor; }
float3 getAtmosAttenuation() { return vary_AtmosAttenuation; }

float3 atmosFragAmbient(float3 light, float3 ambient) { return ambient + light / 2.0; }
float3 atmosFragAffectDirectionalLight(float amount, float3 sun) { return sun * amount; }
float3 scaleDownLightFrag(float3 light) { return light / air.scene_light_strength; }

// Display gamma is handled in the post pass. The original lighting link
// names are used by both converted materials and their GLSL fallbacks.
float3 scaleSoftClipFrag(float3 light) { return light; }
float3 scaleSoftClipFragLinear(float3 light) { return light; }
float3 scaleSoftClip(float3 light) { return light; }
float3 fullbrightScaleSoftClipFrag(float3 light, float3 add, float3 atten) { return light; }
float3 fullbrightScaleSoftClip(float3 light) { return light; }

float3 atmosFragLighting(float3 light, float3 additive, float3 attenuation)
{
    return light * attenuation.r + decode(additive * 2.0) * air.sky_hdr_scale;
}

float3 atmosFragLightingLinear(float3 light, float3 additive, float3 attenuation)
{
    return atmosFragLighting(light, additive, attenuation);
}

float3 atmosLighting(float3 light)
{
    return atmosFragLighting(light, getAdditiveColor(), getAtmosAttenuation());
}

float4 getWaterFogViewNoClip(float3 eye)
{
    float3 ray = normalize(eye);
    float cosine = -dot(ray, air.waterPlane.xyz);
    float height = max(-air.waterPlane.w, 0.0);
    float3 entry = air.waterPlane.w > 0.0 ? ray * air.waterPlane.w / cosine : float3(0);
    float distanceInWater = max(length(eye - entry), 0.1);
    float absorption = air.waterFogDensity;
    float scatter = air.waterFogKS;
    float start = -absorption * pow(0.98, scatter * height);
    float extinction = absorption + scatter * cosine;
    float integral = pow(0.98, extinction * distanceInWater) - 1.0;
    float energy = pow(min(start / extinction * integral, 1.0), 1.0 / 1.7);
    float transmission = pow(0.98, distanceInWater * absorption);
    return float4(decode(air.waterFogColor.rgb) * energy, transmission);
}

float4 getWaterFogView(float3 eye)
{
    if (dot(eye, air.waterPlane.xyz) + air.waterPlane.w > 0.0) return float4(0, 0, 0, 1);
    return getWaterFogViewNoClip(eye);
}

float4 applyWaterFogView(float3 eye, float4 color)
{
    float4 fog = getWaterFogView(eye);
    return float4(color.rgb * fog.w + fog.rgb, color.a);
}

float4 applyWaterFogViewLinearNoClip(float3 eye, float4 color)
{
    float4 fog = getWaterFogViewNoClip(eye);
    return float4(color.rgb * fog.w + fog.rgb, color.a);
}

float4 applyWaterFogViewLinear(float3 eye, float4 color)
{
    if (dot(eye, air.waterPlane.xyz) + air.waterPlane.w > 0.0) return color;
    return applyWaterFogViewLinearNoClip(eye, color);
}

float4 applySkyAndWaterFog(float3 eye, float3 additive, float3 attenuation, float4 color)
{
    // Keep both eye positions explicit. On Mesa D3D12 merging these
    // branches changes rounding in the submerged fragment path.
    bool above = dot(eye, air.waterPlane.xyz) + air.waterPlane.w > 0.0;
    if (air.waterPlane.w > 0.0)
    {
        if (!above) color.rgb = applyWaterFogViewLinearNoClip(eye, color).rgb;
        else color.rgb = atmosFragLighting(color.rgb, additive, attenuation);
    }
    else
    {
        if (above) color.rgb = atmosFragLighting(color.rgb, additive, attenuation);
        else color.rgb = applyWaterFogViewLinearNoClip(eye, color).rgb;
    }
    return color;
}

// The standalone validation entry exercises every symbol. No extra
// interpolation or shader permutation is introduced on the viewer path.
[shader("vertex")]
float4 checkLightingV(float3 position : POSITION, out float3 add : TEXCOORD0,
                      out float3 atten : TEXCOORD1) : SV_Position
{
    add = float3(0.17 + 0.1 * position.x, 0.04, 0.41);
    atten = float3(0.38 + 0.25 * position.y, 0.88, 0.79);
    return float4(position, 1);
}

[shader("fragment")]
void checkLighting(float4 pixel : SV_Position, float3 add : TEXCOORD0, float3 atten : TEXCOORD1,
                   out float4 fog : SV_Target0, out float4 submerged : SV_Target1,
                   out float4 tint : SV_Target2, out float4 light : SV_Target3)
{
    vary_AdditiveColor = add;
    vary_AtmosAttenuation = atten;
    float3 eye = float3(pixel.xy - float2(118, 67), -12.4);
    float4 color = float4(frac(pixel.x * 0.1), frac(pixel.y * 0.31), 0.48, 0.84);
    fog = applyWaterFogView(eye, color);
    submerged = applyWaterFogViewLinear(eye, color);
    tint = applySkyAndWaterFog(eye, add, atten, color);
    float3 a = scaleSoftClipFrag(scaleSoftClipFragLinear(scaleSoftClip(color.xyz)));
    float3 b = fullbrightScaleSoftClipFrag(fullbrightScaleSoftClip(a), add, atten);
    float3 c = atmosFragAmbient(atmosFragAffectDirectionalLight(pixel.x, getSunlitColor()), getAmblitColor());
    light = float4(atmosLighting(b) + scaleDownLightFrag(c + atmosFragLightingLinear(a, add, atten)), 1);
}
