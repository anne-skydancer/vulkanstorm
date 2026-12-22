// SPDX-License-Identifier: GPL-3.0-or-later
// Match the viewer's historic transfer functions. The unrestricted sky
// encoding uses the exact exponent, the clamped display uses 0.41666.
float3 srgb_to_linear(float3 s)
{
    return select(s <= 0.04045, s / 12.92, pow((s + 0.055) / 1.055, 2.4));
}

float4 srgb_to_linear4(float4 s)
{
    return select(s <= 0.04045, s / 12.92, pow((s + 0.055) / 1.055, 2.4));
}

float3 linear_to_srgb(float3 value)
{
    float3 c = clamp(value, 0, 1);
    return select(c < 0.0031308, c * 12.92, 1.055 * pow(c, 0.41666) - 0.055);
}

float3 linear_to_srgb_unclamped(float3 value)
{
    float3 c = max(value, 0);
    return select(c < 0.0031308, c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055);
}

float3 ColorFromRadiance(float3 radiance)
{
    return 1 - exp(-radiance * 0.0001);
}

float3 rgb2hsv(float3 rgb)
{
    float4 k = float4(0, -1.0 / 3, 2.0 / 3, -1);
    float4 p = lerp(float4(rgb.bg, k.wz), float4(rgb.gb, k.xy), step(rgb.b, rgb.g));
    float4 q = lerp(float4(p.xyw, rgb.r), float4(rgb.r, p.yzx), step(p.x, rgb.r));
    float range = q.x - min(q.w, q.y);
    return float3(abs(q.z + (q.w - q.y) / (6 * range + 1e-3)), range / (q.x + 1e-3), q.x);
}

float3 hsv2rgb(float3 hsv)
{
    float3 offset = float3(1, 2.0 / 3, 1.0 / 3);
    float3 ramp = abs(frac(hsv.xxx + offset) * 6 - 3);
    return hsv.z * lerp(float3(1), clamp(ramp - 1, 0, 1), hsv.y);
}

float3 inv_RRTAndODTFit(float3 value)
{
    float3 a = 0.983729 * value - 1;
    float3 b = 0.432951 * value - 0.0245786;
    float3 c = 0.000090537 + 0.238081 * value;
    // Keep this subtraction in its original direction. Negating the
    // discriminant's b instead changes the fused result on Mesa D3D12.
    float3 numerator = 0.0245786 - 0.432951 * value;
    return numerator / (2 * a) - sqrt(pow(b, 2.0) - 4 * a * c) / (2 * a);
}

float3 inv_toneMapACES_Hill(float3 color)
{
    float3x3 undoDisplay = float3x3(0.643038, 0.0592687, 0.0059619,
                                    0.311187, 0.931436, 0.063929,
                                    0.0457755, 0.00929492, 0.930118);
    float3x3 undoScene = float3x3(1.76474, -0.147028, -0.0363368,
                                  -0.675778, 1.16025, -0.162436,
                                  -0.0889633, -0.0132237, 1.19877);
    return mul(inv_RRTAndODTFit(mul(color, undoDisplay)), undoScene);
}

[shader("fragment")]
float4 validateColor(float4 p : SV_Position) : SV_Target
{
    float3 a = srgb_to_linear(p.xyz) + linear_to_srgb(p.xyz) + linear_to_srgb_unclamped(p.xyz);
    float3 b = ColorFromRadiance(a) + hsv2rgb(rgb2hsv(a)) + inv_toneMapACES_Hill(a);
    return srgb_to_linear4(p) + float4(b, 0);
}
