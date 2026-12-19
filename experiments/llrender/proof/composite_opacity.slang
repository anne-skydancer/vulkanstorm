// SPDX-License-Identifier: GPL-3.0-or-later
// Share the identical UV transform and packed surface ABI with cutout raster.
#include "composite_mask.slang"

struct Ground {
    float4 equation;
    uint4 identity;
};
struct Fragment {
    float4 clip : SV_Position;
    nointerpolation uint index : TEXCOORD0;
};
[[vk::binding(3,0)]] StructuredBuffer<Ground> grounds;
[[vk::binding(4,0)]] StructuredBuffer<float2> offsets;
[[vk::binding(8,0)]] Sampler2DMSArray<float2> interval;

float receiver(int3 p, uint i) {
    float3 eq = grounds[p.z].equation.xyz;
    return dot(eq.xy,float2(p.xy)+offsets[i])+eq.z;
}

// Initialize the 8 hardware comparison depths. All following fragments
// test GREATER without updating depth, irrespective of draw order.
[shader("fragment")]
float groundDepth(Fragment f, uint sampleID : SV_SampleIndex) : SV_Depth {
    return saturate(receiver(int3(int2(f.clip.xy),f.index),sampleID));
}

// R is transmission from known material. G is zero whenever any unknown
// surface crosses the ray to this plane, even under a solid proxy. Never
// let an approximate occluder hide missing information from the router.
[shader("fragment")]
float2 opacityPixel(Hit h) : SV_Target {
    Surface s = surfaces[h.material];
    uint mode = uint(s.image.w);
    if (mode == 3) return float2(1,0);
    if (mode == 0) return float2(0,1);
    float a = s.factors.x * albedo.SampleLevel(float3(h.uv,s.image.y),0).a;
    if (mode == 2) return float2(a >= s.factors.y ? 0 : 1,1);
    if (mode == 4 && a >= s.factors.y) return float2(0,1);
    return float2(1-saturate(a),1);
}

[shader("fragment")]
float4 sumInterval(Fragment f) : SV_Target {
    int3 p = int3(int2(f.clip.xy),f.index);
    float4 coverage = 0;
    for (uint i=0;i<8;i++) {
        float z = receiver(p,i);
        if (z>0 && z<=1) {
            float2 t = interval.Load(p,i);
            coverage += float4(1-t.x,1,1-t.x*t.y,1-t.y);
        }
    }
    return coverage*.125;
}
