// SPDX-License-Identifier: GPL-3.0-or-later
// One immutable set of fixed casters and one receiving plane per projection.
// The sample pattern and its ordering must persist across the two passes.
import static_vsm;

struct PatchVertex {
    float4 clip : SV_Position;
    uint layer : SV_RenderTargetArrayIndex;
    nointerpolation uint index : TEXCOORD0;
};
[[vk::binding(2,0)]] StructuredBuffer<float4> rectangles;

// One strip per face. An empty rectangle produces degenerate triangles.
[shader("vertex")]
PatchVertex fillRects(uint layer : TEXCOORD0, uint id : SV_VertexID) {
    float4 r = rectangles[layer];
    float2 xy = lerp(r.xy,r.zw,float2(id&1,(id>>1)&1));
    PatchVertex v;
    v.clip = float4(xy*(2.0/rootPitch)-1,0,1);
    v.layer = layer;
    v.index = layer;
    return v;
}

struct Plane {
    float4 equation;
    uint4 identity;
};
struct Input {
    float4 clip : SV_Position;
    nointerpolation uint index : TEXCOORD0;
};
[[vk::binding(3,0)]] StructuredBuffer<Plane> planes;
[[vk::binding(4,0)]] StructuredBuffer<float2> locations;
[[vk::binding(8,0)]] Sampler2DMSArray<float> depthSamples;
[[vk::binding(10,0)]] Sampler2DArray<uint> fixedMask;

uint blockers(int3 texel, out uint valid) {
    float3 eq = planes[texel.z].equation.xyz;
    uint blocked = 0;
    valid = 0;
    for (int i=0; i<8; ++i) {
        float z = dot(eq.xy,float2(texel.xy)+locations[i])+eq.z;
        if (z>0 && z<=1) {
            uint bit = 1u << i;
            valid |= bit;
            if (depthSamples.Load(texel,i)>z) blocked |= bit;
        }
    }
    return blocked;
}

[shader("fragment")]
uint storeFixed(Input input) : SV_Target {
    uint valid;
    return blockers(int3(int2(input.clip.xy),int(input.index)),valid);
}

[shader("fragment")]
float2 combinePose(Input input) : SV_Target {
    int3 texel = int3(int2(input.clip.xy),int(input.index));
    uint valid;
    uint pose = blockers(texel,valid);
    uint combined = fixedMask.Load(int4(texel,0)) | pose;
    return float2(countbits(combined & valid),countbits(valid)) * (1.0/8.0);
}
