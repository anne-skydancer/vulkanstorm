// SPDX-License-Identifier: GPL-3.0-or-later
// Fully resident comparison for the orbit fixture. Reuse the point probe's
// layout, projections and reversed depth. Any unavailable page fails the test.
#include "point.slang"

[shader("compute")]
[numthreads(32,1,1)]
void weighted(uint3 id : SV_DispatchThreadID) {
    uint count, stride;
    queries.GetDimensions(count, stride);
    if (id.x >= count) return;
    Query q = queries[id.x];
    float3 v = q.position.xyz;
    float r = length(v);
    if (r <= n || r >= f) {
        results[id.x] = uint4(6, asuint(1.0f), 0, 0);
        return;
    }

    uint face = faceOf(v);
    float3 h = project(face, v);
    float2 center = (h.xy/h.z)*float(side) - 0.5;
    float2 base = floor(center);
    float2 phase = center - base;
    float visible = 0;
    uint loads = 0, invalid = 0;
    // Merge four bilinearly interpolated 3x3 comparison kernels. Each axis
    // has weights [1-phase, 1, 1, phase], summing to three.
    for (int j = -1; j <= 2; ++j) {
        for (int i = -1; i <= 2; ++i) {
            float2 offset = float2(i,j);
            float2 w = saturate(2.0 - abs(offset - phase));
            float weight = w.x*w.y;
            if (weight == 0) continue;
            float3 ray = unproject(face, (base + offset + 0.5)/float(side));
            uint other = faceOf(ray);
            float3 s = project(other, ray);
            float2 uv = saturate(0.5 * (s.xy / s.z + 1));
            uint2 texel = min(uint2(uv*(side*2)),side*2-1);
            uint4 entry = pages[4*other + texel.x/side + 2*(texel.y/side)];
            if (!valid(entry, q.expected.xyz)) {
                invalid++;
                continue;
            }
            float z = depths.Load(int4(texel % side,entry.x,0));
            loads++;
            float d = max(n, r * s.z / length(ray) - 0.001);
            if (depthNumerator(d) / d >= z) visible += weight;
        }
    }
    // Diagnostic ABI. Callers must reject any non-zero invalid count.
    results[id.x] = uint4(face, asuint(saturate(visible/9.0)), loads, invalid);
}
