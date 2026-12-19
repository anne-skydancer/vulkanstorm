// SPDX-License-Identifier: GPL-3.0-or-later
// Planar receiver cache. Resolve comparison coverage at the physical sample
// positions, then reconstruct the filtered coverage with bilinear reads.
import static_vsm;
import avatar_shadow;

struct Plane {
    float4 equation; // dz/dx, dz/dy, z at pixel centre (0,0), unused
    uint4 identity;  // projection, static, pose, receiving plane revision
};
struct Entry {
    uint4 root;      // fixed allocation, owner, projection, static revision
    uint4 source;    // fixed snapshot used to build the composite
    uint4 request;   // owner, projection, static, pose
    uint4 target;    // resolved allocation, pose, plane revision, capacity
};
[[vk::binding(1,0)]] StructuredBuffer<Entry> pages;
[[vk::binding(2,0)]] StructuredBuffer<float4> queries;
[[vk::binding(3,0)]] StructuredBuffer<Plane> planes;
[[vk::binding(4,0)]] StructuredBuffer<float2> locations;
[[vk::binding(5,0)]] RWStructuredBuffer<float2> results;
[[vk::binding(8,0)]] Sampler2DMSArray<float> shadowSamples;
[[vk::binding(9,0)]] Sampler2DArray<float2> coverage;

struct Output {
    float4 clip : SV_Position;
    uint layer : SV_RenderTargetArrayIndex;
    nointerpolation uint index : TEXCOORD0;
};

[shader("vertex")]
Output fill(uint layer : TEXCOORD0, uint id : SV_VertexID) {
    Output o;
    o.clip = float4(float2((id<<1)&2,id&2)*2-1,0,1);
    o.layer = layer;
    o.index = layer;
    return o;
}

// The MSAA depth attachment already contains the nearest blocker per sample.
// Store the denominator too, so near/far clipping never invents occlusion.
float2 resolveSamples(float2 screen, uint layer, int count) {
    int2 pixel = int2(screen);
    float3 eq = planes[layer].equation.xyz;
    float2 totals = 0;
    for (int i=0;i<count;i++) {
        float z = dot(eq.xy,float2(pixel)+locations[i])+eq.z;
        float blocker = shadowSamples.Load(int3(pixel,layer),i);
        if (z>0 && z<=1) totals += float2(blocker>z ? 1 : 0,1);
    }
    return totals/count;
}

[shader("fragment")]
float2 resolveFour(Output input) : SV_Target {
    return resolveSamples(input.clip.xy,input.index,4);
}
[shader("fragment")]
float2 resolveEight(Output input) : SV_Target {
    return resolveSamples(input.clip.xy,input.index,8);
}

uint ready(float4 pt) {
    Entry e = pages[uint(pt.w)];
    uint4 t = e.target;
    if (!resident(e.root,e.request.xyz,t.w) ||
        !currentComposite(e.source,e.root,t.xy,e.request.w,t.w) ||
        any(pt.xy<guardWidth-0.5) || any(pt.xy>rootPitch-guardWidth-0.5) ||
        pt.z<=0 || pt.z>1) return ~0u;
    Plane plane = planes[t.x];
    // The host supplies the exact plane ID. Also reject an off-plane
    // receiver even if it was submitted with a valid mapping.
    if (any(plane.identity!=uint4(e.request.yzw,t.z))) return ~0u;
    float3 eq = plane.equation.xyz;
    float expected = dot(eq.xy,pt.xy)+eq.z;
    float tolerance = 8*1.1920929e-7*(abs(eq.z)+dot(abs(eq.xy),abs(pt.xy))+abs(pt.z));
    if (abs(expected-pt.z)>tolerance) return ~0u;
    return t.x;
}

// A C1 join at one eighth. Keep the 50% contour, umbra and fully lit
// endpoints fixed. Maximum change is 1/54 of the incident light.
public float gentleOnset(float shadow) {
    float t = saturate(shadow*8);
    return shadow*t*(2-t);
}

float2 visibility(float2 sums) {
    if (sums.y<=0) return float2(-1);
    float occlusion = saturate(sums.x/sums.y);
    return float2(1-occlusion,1-gentleOnset(occlusion));
}

[shader("vertex")]
float4 oneRead(uint index : SV_VertexID) : SV_Position {
    float4 pt = queries[index];
    uint layer = ready(pt);
    if (layer==~0u) results[index] = float2(-1);
    else results[index] = visibility(coverage.SampleLevel(float3((pt.xy+.5)/rootPitch,layer),0));
    return float4(0,0,0,1);
}

[shader("vertex")]
float4 fourReads(uint index : SV_VertexID) : SV_Position {
    float4 pt = queries[index];
    uint layer = ready(pt);
    if (layer==~0u) results[index] = float2(-1);
    else {
        float3 x = pairTaps(pt.x), y = pairTaps(pt.y);
        float2 a = coverage.SampleLevel(float3(x.x,y.x,layer),0);
        float2 b = coverage.SampleLevel(float3(x.y,y.x,layer),0);
        float2 c = coverage.SampleLevel(float3(x.x,y.y,layer),0);
        float2 d = coverage.SampleLevel(float3(x.y,y.y,layer),0);
        results[index] = visibility(lerp(lerp(a,b,x.z),lerp(c,d,x.z),y.z));
    }
    return float4(0,0,0,1);
}
