// SPDX-License-Identifier: GPL-3.0-or-later
// A single camera pass for the next display's priority hints. The lighting
// shader independently validates residency. A missed vote costs detail only.
#include "point_virtual.slang"
[[vk::binding(7,0)]] RWStructuredBuffer<uint> votes;

[shader("fragment")]
void collectDemand(float4 screen : SV_Position) {
    float4 r = receivers.Load(int3(int2(screen.xy),0));
    if (r.w==0) return;
    for (uint j=0;j<uint(setup[1].w);j++) {
        float4 lamp = setup[21+j];
        float3 p = r.xyz-lamp.xyz;
        if (dot(p,p)>=lamp.w*lamp.w) continue;
        float3 w = weights(p);
        for (int i=0;i<3;i++) {
            if (w[i]>0) InterlockedAdd(votes[j*384+projectRay(p,i).key],1u);
        }
    }
}
