// SPDX-License-Identifier: GPL-3.0-or-later
// Chapter 66. Pixel-local reconstruction for fully observed stacks.
// The ordinary measurement always supplies the mask and depth interval.
#include "alpha_measure.slang"

[[vk::binding(4,0)]] Sampler2D<uint> coverage;
[[vk::binding(5,0)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> observed;

struct OpaqueTest
{
    float4 position : SV_Position;
    [[vk::location(2)]] nointerpolation float opacity : COLOR0;
    [[vk::location(3)]] nointerpolation uint slot : COLOR1;
    uint mask : SV_Coverage;
};

[shader("fragment")]
[earlydepthstencil]
float4 coverOpacity(OpaqueTest s) : SV_Target
{
    float a = s.opacity;
    if (!(a > 0) || a > 1) discard;
    int2 p = int2(s.position.xy);
    uint mask = s.mask & 255;
    if (s.slot == 4)
    {
        // Negative control. A triangle seam drops the entire pixel.
        if (mask == 255) InterlockedAdd(observed[p], 1u);
        else InterlockedOr(observed[p], 0x80000000u);
    }
    else if (s.slot >= 3)
        InterlockedOr(observed[p], 0x80000000u);
    else
    {
        // Each slot describes one known sheet. Adjacent triangles can
        // complete its coverage. Multiple hits on the same lane veto it.
        uint bits = mask << (8 * s.slot);
        uint prior;
        InterlockedOr(observed[p], bits | 0x40000000u, prior);
        if ((prior & bits) != 0) InterlockedOr(observed[p], 0x80000000u);
    }
    return float4(0,0,0,a);
}

// The fixture's opaque depth is constant across the pixel. Stop on
// partial geometry, invalid values, unknown shading or missing prefixes.
// A general producer also needs to veto partial opaque-depth visibility.
bool reconstruct(int2 pixel, out float3 colour)
{
    colour = 0;
    uint count = coverage.Load(int3(pixel, 0));
    if ((count & 0x80000000u) != 0) return false;
    if ((count & 0x40000000u) != 0)
    {
        uint word = count;
        count = 0;
        for (int i = 0; i < 3; ++i)
        {
            uint mask = (word >> (8*i)) & 255;
            if (mask == 255) ++count;
            else if (mask != 0) return false;
        }
    }
    if (count < 2 || count > 3) return false;
    float4 a = float4(halfMax), b = a, c = a;
    for (int i = 0; i < lanes; ++i)
    {
        float4 v = accumulation.Load(pixel, i);
        if (!all(v >= 0) || !all(v < halfMax) || v.a <= 0) return false;
        if (all(v == a) || all(v == b) || all(v == c)) continue;
        if (c.a < halfMax) return false;
        if (v.a < a.a) { c = b; b = a; a = v; }
        else if (v.a < b.a) { c = b; b = v; }
        else c = v;
    }
    if (b.a == halfMax || (count == 3) != (c.a < halfMax)) return false;
    // The accumulation shades every preceding layer, including the
    // selected one. Increasing cumulative alpha gives the prefix order.
    float4 second = b-a;
    float4 last = count == 3 ? c-b : float4(0);
    if (any(second < 0) || any(last < 0) ||
        min(a.a,second.a) < .02 || (count == 3 && last.a < .02) ||
        max(max(a.a,second.a),last.a) > 1.002) return false;
    float remain = 1-a.a;
    colour = a.rgb + remain * second.rgb;
    remain *= saturate(1-second.a);
    colour += remain * last.rgb;
    remain *= saturate(1-last.a);
    for (int i = 0; i < lanes; ++i)
        if (!(abs(transmission.Load(pixel, i).x - remain) < .002)) return false;
    return all(colour >= 0) && all(colour < halfMax);
}

// At partial coverage the lanes can see different stacks. Alpha in the
// additive accumulation is a noisy estimate of opacity. Its true mean is
// already measured by the transmission pass. Estimate the local colour
// slope per unit opacity and bound the departure from the ratio estimator.
Measurement partialEstimate(Measurement m, int2 pixel)
{
    float4 a = m.colour;
    float opacity = m.auxiliary.g;
    if (m.mask.r == 0 || a.a < 1e-4 || opacity < .001 || m.auxiliary.r < 1e-6) return m;
    float4 product = 0;
    float mn = 1, mx = 0;
    for (int i = 0; i < lanes; ++i)
    {
        float4 v = accumulation.Load(pixel, i);
        float t = transmission.Load(pixel, i).x;
        if (!all(v >= 0) || !all(v < halfMax) || !(t >= 0 && t <= 1)) return m;
        mn = min(t, mn);
        mx = max(t, mx);
        product += (v - a) * (v.a - a.a);
    }
    if (mx - mn < .001 || product.a < .01) return m;
    float3 estimate = a.rgb + product.rgb * ((opacity - a.a) / product.a);
    float3 normal = a.rgb * (opacity / a.a);
    float3 change = clamp(estimate - normal, -m.auxiliary.r, m.auxiliary.r);
    float3 adjusted = (normal + change) * (a.a / opacity);
    if (all(adjusted >= 0) && all(adjusted < halfMax))
    {
        m.colour.rgb = adjusted;
        m.mask.r = .25;
    }
    return m;
}

[shader("fragment")]
Measurement partialMeasurement(float4 position : SV_Position)
{
    return partialEstimate(current(position), int2(position.xy));
}

Measurement combine(float4 position, bool moving)
{
    Measurement m = current(position);
    float3 colour;
    if (m.mask.r > 0 && reconstruct(int2(position.xy), colour))
    {
        // The current frame needs no noise filtering on this path.
        m.colour = float4(colour, m.auxiliary.g);
        m.auxiliary.r = 0;
        m.mask.r = .5; // proof-only tag, still nonzero
    }
    else if (moving) m = partialEstimate(m, int2(position.xy));
    return m;
}

// The fixture has a uniform translation. A scene with several motions
// needs the equivalent decision from validated per-pixel motion bounds.
[shader("fragment")]
Measurement prefixMeasurement(float4 position : SV_Position)
{
    return combine(position, true);
}

[shader("fragment")]
Measurement stableMeasurement(float4 position : SV_Position)
{
    return combine(position, false);
}
