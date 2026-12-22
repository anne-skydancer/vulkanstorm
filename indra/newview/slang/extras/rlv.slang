// SPDX-License-Identifier: GPL-3.0-or-later
/**
 *
 * Copyright (c) 2018-2020, Kitty Barnett
 *
 * The source code in this file is provided to you under the terms of the
 * GNU Lesser General Public License, version 2.1, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
 * PARTICULAR PURPOSE. Terms of the LGPL can be found in doc/LGPL-licence.txt
 * in this distribution, or online at http://www.gnu.org/licenses/lgpl-2.1.txt
 *
 * By copying, modifying or distributing this software, you acknowledge that
 * you have read and understood your obligations described above, and agree to
 * abide by those obligations.
 *
 */

struct Effect
{
    float2 screen_res;
    int rlvEffectMode;
    float4 rlvEffectParam1;
    float4 rlvEffectParam2;
    bool2 rlvEffectParam3;
    float4 rlvEffectParam4;
    float2 rlvEffectParam5;
};
[[vk::binding(0, 0)]] ConstantBuffer<Effect> effect;
[[vk::binding(1, 0)]] Sampler2D<float4> diffuseRect;

float depthAt(float2 uv) { __intrinsic_asm "getDepth"; }
float4 scenePosition(float2 uv, float depth) { __intrinsic_asm "getPositionWithDepth"; }

[shader("vertex")]
float4 rlvV(float3 position : POSITION, out float2 vary_fragcoord : TEXCOORD0) : SV_Position
{
    vary_fragcoord = position.xy * 0.5 + 0.5;
    return float4(position, 1);
}

float3 blur13(float2 uv, float2 direction)
{
    float3 result = diffuseRect.Sample(uv).rgb * 0.1964825501511404;
    const float distance[3] = {1.411764705882353, 3.2941176470588234, 5.176470588235294};
    const float weight[3] = {0.2969069646728344, 0.09447039785044732, 0.010381362401148057};
    $for (k in Range(3))
    {
        // Keep the division at each tap. A shared normalized offset changes
        // sub-texel rounding on NVIDIA when the blur radius varies spatially.
        float2 delta = distance[k] * direction;
        result += diffuseRect.Sample(uv + delta / effect.screen_res).rgb * weight[k];
        result += diffuseRect.Sample(uv - delta / effect.screen_res).rgb * weight[k];
    }
    return result;
}

float3 gaussian(float2 uv, float kernel, float2 direction, float strength)
{
    int radius = kernel > 0 ? int(min(kernel * 0.5, 64.0)) : 0;
    float weight = 1.0 / (sqrt(2.0 * 3.14159265) * strength);
    float decay = exp(-0.5 / (strength * strength));
    float rate = decay * decay;
    float3 sum = diffuseRect.Sample(uv).rgb * weight;
    float denominator = weight;
    weight *= decay;
    decay *= rate;
    for (int n = 1; n <= radius; ++n)
    {
        float2 offset = float(n) * direction;
        sum += diffuseRect.Sample(uv - offset / effect.screen_res).rgb * weight;
        sum += diffuseRect.Sample(uv + offset / effect.screen_res).rgb * weight;
        denominator += 2.0 * weight;
        weight *= decay;
        decay *= rate;
    }
    return sum / denominator;
}

[shader("fragment")]
float4 rlvF(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    __requirePrelude("float getDepth(vec2);");
    __requirePrelude("vec4 getPositionWithDepth(vec2, float);");
    float2 uv = vary_fragcoord;
    float3 point = scenePosition(uv, depthAt(uv)).xyz;
    float d = length(point - effect.rlvEffectParam1.xyz);
    float4 bounds = effect.rlvEffectParam2;
    float strength = bounds.x + lerp(0.0, bounds.z - bounds.x, (d - bounds.y) / (bounds.w - bounds.y));
    if (d < bounds.y) strength = effect.rlvEffectParam3.x ? bounds.x : 0;
    if (d > bounds.w) strength = effect.rlvEffectParam3.y ? bounds.z : 0;
    float4 params = effect.rlvEffectParam4;
    float2 axis = effect.rlvEffectParam5;
    float3 color = 0;
    switch (effect.rlvEffectMode)
    {
        case 0:
            color = lerp(diffuseRect.Sample(uv).rgb, params.rgb, strength);
            break;
        case 1:
            color = blur13(uv, axis * strength);
            break;
        case 2:
            color = select(bool3(strength > 0), gaussian(uv, params.x, axis, strength), diffuseRect.Sample(uv).rgb);
            break;
        case 3:
        {
            float3 base = diffuseRect.Sample(uv).rgb;
            float r = diffuseRect.Sample(uv + params.xy / effect.screen_res).r;
            float b = diffuseRect.Sample(uv + params.zw / effect.screen_res).b;
            color = lerp(base, float3(r, base.g, b), strength);
            break;
        }
        case 4:
        {
            float2 width = max(1.0, round(params.xy * sign(strength))) / effect.screen_res;
            color = diffuseRect.Sample(width * floor(uv / width)).rgb;
            break;
        }
    }
    return float4(color, 0);
}
