// SPDX-License-Identifier: GPL-3.0-or-later
import fullscreen;

[[vk::binding(0, 0)]] Sampler2D<float4> diffuseRect;
[[vk::binding(1, 0)]] Sampler2D<float4> emissiveRect;

// Combine all four channels. The two targets may have different resolutions.
[shader("fragment")]
float4 glowCombine(ScreenPoint point) : SV_Target0
{
    return diffuseRect.Sample(point.uv) + emissiveRect.Sample(point.uv);
}

// FXAA reads the edge signal from alpha. Preserve the viewer's blue weight
// (0.144) and the original RGB even when the signal exceeds one.
[shader("fragment")]
float4 glowLuma(ScreenPoint point) : SV_Target0
{
    float3 rgb = diffuseRect.Sample(point.uv).rgb;
    return float4(rgb, dot(rgb, float3(0.299, 0.587, 0.144)));
}
