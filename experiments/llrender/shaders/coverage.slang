// SPDX-License-Identifier: GPL-3.0-or-later
module coverage;

uint mix32(uint x) {
    x=x*747796405u+2891336453u;
    x=(x^(x>>((x>>28u)+4u)))*277803737u;
    return x^(x>>22u);
}

float fraction24(uint x) { return float(x>>8u)*(1.0/16777216.0); }

public uint coverage8(Sampler2D<uint> masks, float a, uint2 xy, uint2 identity, uint primitive) {
    if ((asuint(a)&0x7f800000u)==0x7f800000u) discard;
    uint seed=mix32(mix32(identity.x*0x9e3779b9u+0x7f4a7c15u)^mix32(primitive+0x632be5abu));
    uint index=(xy.x&63u)+((xy.y&63u)<<6u);
    uint rank=masks.Load(int3(index&2047u,9u+(index>>11u),0));
    uint step=identity.y*0x9e3779b9u;
    float xi=frac((float(rank)+0.5)/4096.0+fraction24(mix32(seed^0x2545f491u))+fraction24(step));
    uint count=min(8u,uint(floor(saturate(a)*8.0+xi)));
    uint frameKey=identity.y==0u ? seed : mix32(seed+step);
    uint column=mix32(frameKey^mix32(xy.x|(xy.y<<16u))^0x5bd1e995u)>>21u;
    return masks.Load(int3(column,count,0));
}
