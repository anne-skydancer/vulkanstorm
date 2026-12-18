// SPDX-License-Identifier: GPL-3.0-or-later
// Independent virtual shadow page experiment. The page table and result
// formats here are for this entry point only. Reuse the point probe's basis.
#include "point.slang"

// Page.x = depth layer [0..7], sheet count [8..9], first sheet layer [10..31].
// The two pools allocate independently. One revision covers both. A count
// of three signals overflow. Never consume a truncated stack. Store linear RGB
// transmission and linear axial distance / f, in RGBA16 UNORM.
[[vk::binding(6,0)]] Sampler2DArray<float4> sheets;
#ifdef LOCAL_CASTER_REVISIONS
// The producer publishes a page's stamp only with its completed data.
// The receiver's independent requirements change as soon as a caster moves.
[[vk::binding(7,0)]] StructuredBuffer<uint> requiredCaster;
#endif

uint sheetCount(uint word) { return (word >> 8) & 3; }
bool usable(uint4 page, uint3 expected) {
    uint count = sheetCount(page.x);
    return count <= 2 && (page.x >> 10) + count <= 60
        && valid(uint4(page.x & 255, page.yzw), expected);
}

float3 through(uint layer, uint2 xy, float distanceToReceiver) {
    float4 sheet = sheets.Load(int4(xy, layer, 0));
    return sheet.a * f < distanceToReceiver ? sheet.rgb : float3(1);
}

float3 sampleRay(float3 ray, float radius, uint table, uint3 expected,
#ifdef LOCAL_CASTER_REVISIONS
                 float4 surface,
#endif
                 inout uint quality) {
    uint face = faceOf(ray);
    float3 h = project(face, ray);
    float2 uv = saturate(0.5 * (h.xy / h.z + 1));
    uint2 xy = min(uint2(uv*(side*2)), side*2-1);
#ifdef SPLIT_PAGES
    // Both sets must supply the same ray at a common valid resolution.
    uint4 page, stationary;
    float width = side * 2;
    if (!pairAt(table+4*face+xy.x/side+2*(xy.y/side),expected,page,stationary)) {
        if (!pairAt(table+24+face,expected,page,stationary)) {
            quality |= 2;
            return float3(1);
        }
        width = side;
        quality |= 1;
        xy >>= 1;
    }
#else
    uint4 page = pages[table + 4*face + xy.x/side + 2*(xy.y/side)];
#ifdef LOCAL_CASTER_REVISIONS
    float width = side * 2;
    expected.z = requiredCaster[table + 4*face + xy.x/side + 2*(xy.y/side)];
#endif
    if (!usable(page, expected)) {
        page = pages[table + 24+face];
#ifdef LOCAL_CASTER_REVISIONS
        width = side;
        expected.z = requiredCaster[table + 24+face];
#endif
        if (!usable(page, expected)) {
            quality |= 2;
            return float3(1); // explicit missing sample, never a parity pass
        }
        quality |= 1;
        xy >>= 1;
    }
#endif
#ifndef SPLIT_PAGES
    uint physical = page.x & 255;
    uint count = sheetCount(page.x);
#endif
#ifdef LOCAL_CASTER_REVISIONS
    float d = max(n, radius * h.z / length(ray) - 0.001);
    // Intersect the actual stored texel's ray. Its centre may change
    // across a cube edge or when falling back to a coarser page.
    float3 storedRay = unproject(face,(float2(xy)+0.5)*(2.0/width)-1.0);
    d = receiverDistance(surface,storedRay,d,quality);
    xy %= side;
#else
    xy %= side;
    float d = max(n, radius * h.z / length(ray) - 0.001);
#endif
#ifdef SPLIT_PAGES
    return pageFactor(page,xy,d)*pageFactor(stationary,xy,d);
#else
    float z = depths.Load(int4(xy, physical, 0));
    if (depthNumerator(d) / d < z) return float3(0);
    if (count == 0) return float3(1);
    uint first = page.x >> 10;
    float3 transmission = through(first, xy, d);
    if (count == 2) transmission *= through(first+1, xy, d);
    return transmission;
#endif
}

float3 resolveLight(Query q, uint table, out uint quality) {
    quality = 0;
    float3 v = q.position.xyz;
    float radius = length(v);
    if (!(radius > n && radius < f)) {
        quality = 4;
        return float3(1);
    }
    uint face = faceOf(v);
    float3 h = project(face, v);
    float2 centre = h.xy / h.z * float(side) - 0.5;
    float2 base = floor(centre);
#ifdef LOCAL_CASTER_REVISIONS
    float4 surface = surfaceAt(v,float2(q.position.w,asfloat(q.expected.w)));
#endif
    float3 energy = float3(0);
    // The same 3x3 bilinear kernel as the opaque control. Accumulate
    // complete ray contributions. No product of independently blurred maps.
    for (int j = -1; j <= 2; ++j) {
        for (int i = -1; i <= 2; ++i) {
            float2 tap = base + float2(i,j);
            float2 w = saturate(2.0 - abs(tap - centre));
            float weight = w.x * w.y;
            if (weight == 0) continue;
            float3 ray = unproject(face, (tap + 0.5) / float(side));
            energy += weight * sampleRay(ray, radius, table, q.expected.xyz,
#ifdef LOCAL_CASTER_REVISIONS
                                         surface,
#endif
                                         quality);
        }
    }
    return energy / 9.0;
}

[shader("compute")]
[numthreads(32,1,1)]
void visibility(uint3 id : SV_DispatchThreadID) {
    uint count, stride, quality;
    queries.GetDimensions(count, stride);
    if (id.x >= count) return;
    float3 value = resolveLight(queries[id.x], 0, quality);
    results[id.x] = uint4(asuint(value), quality);
}

// In the pair fixture expected.w holds the influence radius as float bits.
// position.w is incident intensity after cone and distance attenuation.
// Out of range means no incident light. A missing page for an eligible
// light is different: keep its incident light and flag the fallback.
float3 lighting(Query q, uint table, out uint quality) {
    float reach = asfloat(q.expected.w);
    if (!(reach > 0 && dot(q.position.xyz, q.position.xyz) < reach * reach)) {
        quality = 8;
        return float3(0);
    }
    return q.position.w * resolveLight(q, table, quality);
}

// Two independent light-relative projections of one receiver.
[shader("compute")]
[numthreads(32,1,1)]
void litPair(uint3 id : SV_DispatchThreadID) {
    uint count, stride, qa, qb;
    queries.GetDimensions(count, stride);
    if (id.x >= count / 2) return;
    Query a = queries[2*id.x];
    Query b = queries[2*id.x+1];
    float3 value = lighting(a, 0, qa) + lighting(b, 30, qb);
    results[id.x] = uint4(asuint(value), qa | (qb << 4));
}
