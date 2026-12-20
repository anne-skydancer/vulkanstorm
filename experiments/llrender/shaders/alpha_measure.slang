// SPDX-License-Identifier: GPL-3.0-or-later
// Eight-lane measurement contract from Vulkanstorm alphaStochasticCurrentF
// (Anne Skydancer, 2026), including the grain measure and non-finite rules
// from Aurora Viewer PR 3663 (Gaalrauch / Rohacan Hirons).
[[vk::binding(0,0)]] Sampler2DMS<float4> accumulation;
[[vk::binding(1,0)]] Sampler2DMS<float2> transmission;
[[vk::binding(2,0)]] Sampler2DMS<float> stochasticDepth;
[[vk::binding(3,0)]] Sampler2D<float> opaqueDepth;

static const int lanes = 8;
static const float halfMax = 65504.0;

[shader("vertex")]
float4 screen(uint id : SV_VertexID) : SV_Position
{
    return float4(id == 1 ? 3 : -1, id == 2 ? 3 : -1, 0, 1);
}

bool nanBits(float value)
{
    return (asuint(value) & 0x7fffffffu) > 0x7f800000u;
}

float4 contribution(float4 value)
{
    // Drop the entire sample on any NaN. Infinities are still clamped.
    bool bad = nanBits(value.x) || nanBits(value.y) || nanBits(value.z) || nanBits(value.w);
    return bad ? float4(0) : clamp(value, float4(0), float4(halfMax));
}

struct Measurement
{
    float4 colour : SV_Target0;
    float4 auxiliary : SV_Target1;
    float4 mask : SV_Target2;
};

[shader("fragment")]
Measurement current(float4 position : SV_Position)
{
    int2 pixel = int2(position.xy);
    float opaque = opaqueDepth.Load(int3(pixel, 0));
    float4 weight = 0;
    float3 moment = 0;
    float squaredAlpha = 0;
    float nearest = 1, farthest = 0;
    for (int i = 0; i < lanes; ++i)
    {
        float4 a = contribution(accumulation.Load(pixel, i));
        weight += a;
        if (a.a > 1e-5)
        {
            moment += a.rgb * a.rgb / a.a;
            squaredAlpha += a.a * a.a;
        }
        float z = stochasticDepth.Load(pixel, i);
        nearest = min(nearest, z);
        // The opaque depth copied into uncovered lanes is not a layer.
        if (z < opaque - 1e-5) farthest = max(farthest, z);
    }
    float through = 0, glow = 0;
    for (int i = 0; i < lanes; ++i)
    {
        float2 t = transmission.Load(pixel, i);
        through += nanBits(t.x) ? 1.0 : clamp(t.x, 0.0, 1.0);
        glow += nanBits(t.y) ? 0.0 : clamp(t.y, 0.0, halfMax);
    }
    float opacity = clamp(1.0 - through / float(lanes), 0.0, 1.0);
    // Zero denotes no transparent depth winner, even on a lit wall.
    // A winner at window depth zero has inverse depth one.
    float farInverse = nearest < opaque - 1e-5 ? 1.0 - farthest : 0.0;
    float4 average = weight / float(lanes);
    float grain = 0;
    if (weight.a > 1e-5)
    {
        float3 mean = weight.rgb / weight.a;
        float3 variance = max(moment / weight.a - mean * mean, float3(0));
        float count = weight.a * weight.a / max(squaredAlpha, 1e-10);
        grain = average.a * sqrt(max(variance.x, max(variance.y, variance.z)) / max(count - 1.0, 1.0));
    }
    bool active = any(weight != float4(0)) || opacity != 0 || glow > 0 || grain != 0;
    Measurement result;
    result.colour = min(average, float4(halfMax));
    result.auxiliary = float4(min(grain, halfMax), opacity, 1.0 - nearest, farInverse);
    result.mask = float4(active ? 1 : 0, 0, 0, 0);
    return result;
}
