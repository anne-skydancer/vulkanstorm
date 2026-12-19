// SPDX-License-Identifier: GPL-3.0-or-later
// Use the original allocation, pose, plane, clipping and gentle-onset checks.
#include "coverage.slang"

struct Receiver {
    uint plane;
    uint kind;      // 1 = positively identified ground. All others stay detailed.
    uint complete;  // all active caster geometry represented in this publication
    float detailed;
};
[[vk::binding(0,0)]] StructuredBuffer<Receiver> receivers;
[[vk::binding(10,0)]] Sampler2DArray<float4> bounds;

[shader("vertex")]
float4 routedGround(uint i : SV_VertexID) : SV_Position {
    Receiver r = receivers[i];
    float4 p = queries[i];
    // z/w are only plane depth and virtual face. Geometry ownership is
    // independent of those values, even at exactly coincident shoe soles.
    results[i] = float2(r.detailed,-1);
    if (r.kind==1 && r.complete==1 && r.plane!=0 && p.w>=0 && p.w<6 &&
        floor(p.w)==p.w && pages[uint(p.w)].target.z==r.plane) {
        uint layer = ready(p);
        if (layer!=~0u) {
            float3 x = pairTaps(p.x), y = pairTaps(p.y);
            float4 a = bounds.SampleLevel(float3(x.x,y.x,layer),0);
            float4 b = bounds.SampleLevel(float3(x.y,y.x,layer),0);
            float4 c = bounds.SampleLevel(float3(x.x,y.y,layer),0);
            float4 d = bounds.SampleLevel(float3(x.y,y.y,layer),0);
            float4 s = lerp(lerp(a,b,x.z),lerp(c,d,x.z),y.z);
            if (s.y>0) {
                float best = visibility(s.xy).y;
                float worst = visibility(s.zy).y;
                // With positive reconstruction weights, any unresolved
                // contribution in the sampled footprint prevents replacement.
                if (s.w==0 && s.x==s.z) results[i]=float2(best,0);
                else results[i]=float2(r.detailed,1+max(best-worst,0));
            }
        }
    }
    return float4(0,0,0,1);
}
