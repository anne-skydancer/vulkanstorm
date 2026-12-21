// SPDX-License-Identifier: GPL-3.0-or-later
#include "color.slang"
#include "tonemap.slang"

struct Display
{
    float2 tc_scale;
    float2 screen_res;
    float4 frame_rect;
    float3 border_color;
    float border_thickness;
    float3 vignette;
    float mipLevel;
    float gamma;
    float dt;
    float diffuse_luminance_scale;
    float4 dynamic_exposure_params;
    float4 dynamic_exposure_params2;
};
[[vk::binding(2, 0)]] ConstantBuffer<Display> display;
[[vk::binding(3, 0)]] Sampler2D<float4> diffuseRect;
[[vk::binding(4, 0)]] Sampler2D<float4> emissiveRect;
[[vk::binding(5, 0)]] Sampler2D<float4> normalMap;

[shader("vertex")]
float4 postDeferredV(float3 position : POSITION, out float2 vary_fragcoord : TEXCOORD0,
                     out float2 vary_tc : TEXCOORD1) : SV_Position
{
    vary_fragcoord = position.xy * 0.5 + 0.5;
    vary_tc = vary_fragcoord * display.tc_scale;
    return float4(position, 1);
}

[shader("fragment")]
float4 postDeferredVisualizeBuffers(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    return diffuseRect.SampleLevel(vary_fragcoord, display.mipLevel);
}

float3 displayGamma(float3 input)
{
    float3 color = linear_to_srgb(input);
#ifdef LEGACY_GAMMA
    color = 1.0 - pow(1.0 - clamp(color, 0, 1), display.gamma);
#endif
    return clamp(color, 0, 1);
}

[shader("fragment")]
float4 postDeferredGammaCorrect(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    float4 image = diffuseRect.Sample(vary_fragcoord);
    return float4(displayGamma(image.rgb), image.a);
}

[shader("fragment")]
float4 postDeferredTonemap(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    float4 value = diffuseRect.Sample(vary_fragcoord);
#ifdef NO_POST
    float3 color = clamp(value.rgb, 0, 1);
#else
    float3 color = toneMap(value.rgb);
#endif
#ifdef GAMMA_CORRECT
    color = displayGamma(color);
#endif
    return float4(clamp(color, 0, 1), value.a);
}

[shader("fragment")]
float4 exposureF() : SV_Target
{
    float4 curve = display.dynamic_exposure_params;
    float luma = clamp(emissiveRect.SampleLevel(float2(0.5), 8).r, 0, curve.x) / curve.x;
    float target = lerp(curve.z, curve.y, pow(luma, 2.0));
#ifdef USE_LAST_EXPOSURE
    float before = exposureMap.Sample(float2(0.5)).r;
    float rate = -log(curve.w) / display.dynamic_exposure_params2.w;
    target = lerp(before, target, 1 - exp(-rate * display.dt));
#endif
    return max(float4(target, target, target, display.dt), 0);
}

[shader("fragment")]
float4 luminanceF(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    float2 uv = vary_fragcoord * 0.6 + 0.2;
    uv.y -= 0.1;
    float3 color = diffuseRect.Sample(uv).rgb;
    float flag = normalMap.Sample(uv).w;
    // The alpha channel encodes skip-atmosphere at 0 and HDRI at 1.
    if (!(abs(flag - 1) < 0.1) && !(abs(flag) < 0.1)) color *= display.diffuse_luminance_scale;
    color += emissiveRect.Sample(uv).rgb;
    return float4(max(dot(float3(0.2126, 0.7152, 0.0722), color), 0));
}

[shader("fragment")]
float4 exoVignetteF(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    float4 image = diffuseRect.Sample(vary_fragcoord);
    float2 offset = vary_fragcoord - 0.5;
    float radial = 1 - dot(offset, offset);
    float3 shape = display.vignette;
    float attenuation = lerp(1.0, radial * radial * radial * radial * shape.z, shape.x);
    image.rgb *= clamp(pow(attenuation, shape.y), 0, 1);
    return image;
}

[shader("fragment")]
float4 snapshotFrameF(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    float4 color = diffuseRect.Sample(vary_fragcoord);
    float2 pixel = vary_fragcoord * display.screen_res;
    float4 frame = display.frame_rect * display.screen_res.xyxy;
    float2 lo = frame.xy - display.border_thickness;
    float2 hi = frame.zw + display.border_thickness;
    if (any(pixel < lo) || any(pixel > hi))
    {
        float3 sum = 0;
        for (int x = -1; x <= 1; ++x)
        {
            for (int y = -1; y <= 1; ++y)
            {
                float2 offset = float2(x, y) * 2 / display.screen_res;
                sum += diffuseRect.Sample(vary_fragcoord + offset).rgb;
            }
        }
        color.rgb = dot(sum / 9, float3(0.299, 0.587, 0.114));
    }
    else if (any(pixel < frame.xy) || any(pixel > frame.zw))
    {
        color.rgb = lerp(color.rgb, display.border_color, 0.5);
    }
    return color;
}
