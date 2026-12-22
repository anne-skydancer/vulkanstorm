// SPDX-License-Identifier: GPL-3.0-or-later
// Fixed and translucent depth share exactly the same footprint and
// receiver-plane reference at each tap. The dynamic layer is independent.
#if PACKET
#include "../lampTransmission.slang"
#endif

Sampler2D<float> proj_shadow_atlas;
static const float minimumRadius = 2.25;
static const float maximumRadius = 12.;
static const float maximumMetres = .045;
static const int searchCount = 12;
static const int filterCount = 32;

float planeLimit() { __intrinsic_asm "(SHADOW_PLANE_BIAS_MAX_TEXELS)"; }

float2 disc(int k, int count)
{
    float radius = sqrt((float(k) + .5) / float(count));
    float phase = float(k) * 2.39996323;
    return radius * float2(cos(phase), sin(phase));
}

float2x2 rotation()
{
    float2 p = pixelCoord();
    float phase = frac(52.9829189 * frac(.06711056 * p.x + .00583715 * p.y)) * 6.2831853;
    float c = cos(phase), s = sin(phase);
    return float2x2(c, s, -s, c);
}

// The last weight is (1-x)(1-y). Using both negative factors keeps Slang
// from hoisting the subtractions shared by the first and third taps. This
// preserves the reference driver's rounding of the filtered edge.
[ForceInline]
float4 bilinear(float2 f)
{
    return float4((1 - f.x) * f.y, f.x * f.y, f.x * (1 - f.y), (f.x - 1) * (f.y - 1));
}

// textureGather returns NW, NE, SE, SW. Clamp the pair of texel centres
// before gathering and duplicate the boundary samples, including corners.
float4 depths(float4 tile, float2 uv, float3 c, float2 slope, float bias, float limit,
              bool edge, out float4 reference, out float2 f)
{
    float n = tile.z;
    float2 t = uv * n - .5;
    float2 b = floor(t);
    f = t - b;
    float2 offset = (b + .5) / n - c.xy;
    float e = 1. / n;
    float4 dx = offset.x + float4(0, e, e, 0);
    float4 dy = offset.y + float4(e, e, 0, 0);
    reference = c.z - bias + clamp(slope.x * dx + slope.y * dy, -limit, 0.);
    float2 q = edge ? clamp(b, 0., n - 2.) : b;
    float4 z = proj_shadow_atlas.GatherRed((tile.xy + q + 1.) * tile.w);
    if (edge)
    {
        z = b.x >= n - 1 ? z.yyzz : (b.x < 0 ? z.xxww : z);
        z = b.y >= n - 1 ? z.xyyx : (b.y < 0 ? z.wzzw : z);
    }
    return z;
}

#if PACKET
float3 tintLoss(uint slot, float2 uv, float side, float4 reference, float4 visible)
{
    if (slot == 0) return 0;
    int2 basePixel = int2(floor(uv * side - .5));
    const int2 order[4] = { int2(0, 1), int2(1, 1), int2(1, 0), int2(0, 0) };
    float3 lost = 0;
    for (int i = 0; i < 4; ++i)
    {
        if (visible[i] <= 0.) continue;
        int2 p = clamp(basePixel + order[i], 0, int(side) - 1);
        lost += visible[i] * (1. - readTint(slot, uint2(p), reference[i]));
    }
    return lost;
}
#endif

Visibility penumbra(uint slot, float4 tile, float3 c, float2 slope, float bias,
                    float limit, float2 radius, bool edge, float2x2 rot)
{
    float lit = 0, total = 0;
#if PACKET
    float3 lost = 0;
#endif
    for (int k = 0; k < filterCount; ++k)
    {
        float2 offset = mul(disc(k, filterCount), rot);
        float2 uv = c.xy + offset * radius / tile.z;
        float4 reference;
        float2 f;
        float4 z = depths(tile, uv, c, slope, bias, limit, edge, reference, f);
        float4 weights = bilinear(f * f * (3 - 2 * f));
        float r2 = (float(k) + .5) / float(filterCount);
        float w = exp(-2. * r2);
        float4 visible = float4(z >= reference);
        lit += w * dot(visible, weights);
#if PACKET
        if (slot != 0) lost += w * tintLoss(slot, uv, tile.z, reference, visible * weights);
#endif
        total += w;
    }
#if PACKET
    return max(float3(lit / total) - lost / total, 0.);
#else
    return lit / total;
#endif
}

Visibility stSpotFilterTile(uint slot, float4 tile, float3 c, float2 slope, float bias,
                            float texelZ, float2 pen, float2 kmax)
{
    float2 search = clamp(max(pen * c.z, minimumRadius + 1.5), minimumRadius, kmax);
    float radius = max(search.x, search.y);
    float limit = texelZ * max(planeLimit(), 8. * (radius + 1.));
#ifndef DIRECTIONAL
    float4 grid = shadowGrid();
    if (grid.x < 0 || grid.w > 0) limit = solidLimit(slope, radius, tile.z, texelZ, limit);
#endif
    float2 tc = c.xy * tile.z - .5;
    bool edge = any(tc - radius < 1.) || any(tc + radius > tile.z - 2.);
    float2x2 rot = rotation();

    // Weight nearby blockers continuously before deriving a filter width.
    float zSum = 0, blocked = 0, total = 0;
    for (int k = 0; k < searchCount; ++k)
    {
        float2 offset = k == 0 ? float2(0) : mul(disc(k, searchCount), rot);
        float4 reference;
        float2 f;
        float4 z = depths(tile, c.xy + offset * search / tile.z, c, slope, bias, limit, edge, reference, f);
        float4 weights = bilinear(f);
        float4 blockers = float4(z < reference);
        blocked += dot(blockers, weights);
        total += 1.;
        zSum += dot(blockers * weights, z);
    }
    if (blocked <= 1.e-4)
    {
#if PACKET
        if (slot != 0)
        {
            float4 reference;
            float2 f;
            float4 z = depths(tile, c.xy, c, slope, bias, limit, edge, reference, f);
            float4 weights = bilinear(f * f * (3. - 2. * f));
            return max(0., 1. - tintLoss(slot, c.xy, tile.z, reference, weights * float4(z >= reference)));
        }
#endif
        return 1;
    }
    if (blocked >= total - 1.e-4) return 0;
    float2 filter = clamp(pen * max(c.z - zSum / blocked, 0.), minimumRadius, kmax);
    return penumbra(slot, tile, c, slope, bias, limit, filter, edge, rot);
}
