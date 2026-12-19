// SPDX-License-Identifier: GPL-3.0-or-later
// Cost fixture only. Independent of the viewer lookup and packing ABI.
import avatar_shadow;
[[vk::binding(0,0)]] StructuredBuffer<Projection> faces;
[[vk::binding(6,0)]] Sampler2DMS<float> scratch;

[shader("vertex")]
float4 castCrowd(float3 p : POSITION, uint face : TEXCOORD0) : SV_Position {
    return castAvatar(p,faces[face]);
}

[shader("fragment")]
void depthOnly() {}

struct Fragment {
    float4 position : SV_Position;
    nointerpolation uint face : TEXCOORD0;
};

// Two axial centres split at the midpoint of the nonempty range. Store
// their 12-bit normalized means and two independent 4-bit vote counts.
[shader("fragment")]
uint resolveCrowd(Fragment pixel) : SV_Target {
    Projection p = faces[pixel.face];
    float n=p.origin.w, f=p.front.w;
    float z[8];
    float lo=1, hi=0;
    for (int i=0; i<8; ++i) {
        float d=scratch.Load(int2(pixel.position.xy),i);
        float t=n/(n+d*(f-n));  // axial depth divided by far
        z[i]=d>0 ? t : 0;
        if (d>0) { lo=min(lo,t); hi=max(hi,t); }
    }
    if (hi==0) return 0;
    float2 totals=0, votes=0;
    for (int j=0; j<8; ++j) {
        float2 active=float2(z[j]>0 && z[j]<=.5*(lo+hi) ? 1:0, z[j]>.5*(lo+hi) ? 1:0);
        totals+=active*z[j];
        votes+=active;
    }
    uint2 mean=uint2(round(saturate(totals/max(votes,1))*4095));
    return mean.x | (mean.y<<12) | (uint(votes.x)<<24) | (uint(votes.y)<<28);
}
