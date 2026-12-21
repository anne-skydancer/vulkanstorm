// SPDX-License-Identifier: GPL-3.0-or-later
// The viewer exposes Khronos PBR Neutral and the ACES approximation by
// Stephen Hill. Preserve both the exposure multiplier and the linear blend.
struct Tonemap
{
    float exposure;
    float tonemap_mix;
    int tonemap_type;
};
[[vk::binding(0, 0)]] ConstantBuffer<Tonemap> mapping;
[[vk::binding(1, 0)]] Sampler2D<float4> exposureMap;

float3 toneMapACES_Narkowicz(float3 c)
{
    return clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0, 1);
}

float3 RRTAndODTFit(float3 c)
{
    float3 numerator = c * (c + 0.0245786) - 0.000090537;
    float3 denominator = c * (0.983729 * c + 0.432951) + 0.238081;
    return numerator / denominator;
}

float3 toneMapACES_Hill(float3 c)
{
    float3x3 scene = float3x3(0.59719, 0.07600, 0.02840,
                              0.35458, 0.90834, 0.13383,
                              0.04823, 0.01566, 0.83777);
    float3x3 display = float3x3(1.60475, -0.10208, -0.00327,
                                -0.53108, 1.10813, -0.07276,
                                -0.07367, -0.00605, 1.07602);
    return clamp(mul(RRTAndODTFit(mul(c, scene)), display), 0, 1);
}

float3 PBRNeutralToneMapping(float3 c)
{
    static const float knee = 0.8 - 0.04;
    static const float range = 1.0 - knee;
    float floorValue = min(c.r, min(c.g, c.b));
    c -= floorValue < 0.08 ? floorValue - 6.25 * floorValue * floorValue : 0.04;
    float peak = max(c.r, max(c.g, c.b));
    if (peak < knee) return c;
    float compressed = 1.0 - range * range / (peak + range - knee);
    c *= compressed / peak;
    float fade = 1.0 - 1.0 / (0.15 * (peak - compressed) + 1);
    return lerp(c, float3(compressed), fade);
}

float3 toneMapNoExposure(float3 c)
{
    float3 mapped = c;
    switch (mapping.tonemap_type)
    {
        case 0: mapped = PBRNeutralToneMapping(c); break;
        case 1: mapped = toneMapACES_Hill(c); break;
    }
    return clamp(lerp(c, mapped, mapping.tonemap_mix), 0, 1);
}

float3 toneMap(float3 value)
{
    float gain = mapping.exposure * exposureMap.Sample(float2(0.5)).r;
    return toneMapNoExposure(value * gain);
}

void debugExposure(inout float3 color, float2 uv)
{
    float level = exposureMap.Sample(float2(0.5)).r * 0.5;
    if (abs(uv.y - level) < 0.01 && uv.x < 0.1) color = float3(1, 0, 0);
}

[shader("fragment")]
float4 validateTonemap(float4 p : SV_Position) : SV_Target
{
    float3 result = toneMap(p.xyz) + toneMapACES_Narkowicz(p.xyz);
    debugExposure(result, p.xy);
    return float4(result, 1);
}
