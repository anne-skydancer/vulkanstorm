// SPDX-License-Identifier: GPL-3.0-or-later
// Sample history is keyed by face, local primitive and frame, never draw order.
[[vk::binding(0,0)]] Sampler2D<uint> masks;
struct Raster {
    float4 position : SV_Position;
    nointerpolation float4 rgba : COLOR0;
    nointerpolation uint2 identity : TEXCOORD0;
};

[shader("vertex")]
Raster face(float2 corner : POSITION, float4 xySizeDepth : TEXCOORD0,
            float4 rgba : COLOR0, uint2 identity : TEXCOORD1) {
    Raster result;
    result.position=float4(xySizeDepth.xy+corner*xySizeDepth.z,xySizeDepth.w,1);
    result.rgba=rgba;
    result.identity=identity;
    return result;
}

uint mix32(uint x) {
    x=x*747796405u+2891336453u;
    x=(x^(x>>((x>>28u)+4u)))*277803737u;
    return x^(x>>22u);
}

float fraction24(uint x) { return float(x>>8u)*(1.0/16777216.0); }

[shader("fragment")]
uint mark(Raster r, uint primitive : SV_PrimitiveID) : SV_Coverage {
    if ((asuint(r.rgba.a)&0x7f800000u)==0x7f800000u) discard;
    uint2 xy=uint2(r.position.xy);
    uint seed=mix32(mix32(r.identity.x*0x9e3779b9u+0x7f4a7c15u)^mix32(primitive+0x632be5abu));
    uint index=(xy.x&63u)+((xy.y&63u)<<6u);
    uint rank=masks.Load(int3(index&2047u,9u+(index>>11u),0));
    uint step=r.identity.y*0x9e3779b9u;
    float xi=frac((float(rank)+0.5)/4096.0+fraction24(mix32(seed^0x2545f491u))+fraction24(step));
    uint count=min(8u,uint(floor(saturate(r.rgba.a)*8.0+xi)));
    uint frameKey=r.identity.y==0u ? seed : mix32(seed+step);
    uint column=mix32(frameKey^mix32(xy.x|(xy.y<<16u))^0x5bd1e995u)>>21u;
    return masks.Load(int3(column,count,0));
}

// Mode is selected by fixed-function blending and depth state. Finite
// flat material fixtures stand in for the ordinary shaded accumulation.
[shader("fragment")]
float4 colour(Raster r) : SV_Target {
    return r.rgba;
}

[[vk::binding(1,0)]] Sampler2DMS<float4> accumulated;
[[vk::binding(2,0)]] Sampler2DMS<float2> transmission;
[[vk::binding(3,0)]] Sampler2DMS<float> depth;

[shader("vertex")]
float4 screen(uint id : SV_VertexID) : SV_Position {
    return float4(id==1 ? 3 : -1, id==2 ? 3 : -1,0,1);
}

struct Inspection {
    float4 rgbWeight : SV_Target0;
    float4 transDepth : SV_Target1;
};

[shader("fragment")]
Inspection inspect(float4 p : SV_Position) {
    int2 pixel=int2(p.xy)/int2(8,1);
    int s=int(p.x)&7;
    Inspection value;
    value.rgbWeight=accumulated.Load(pixel,s);
    value.transDepth=float4(transmission.Load(pixel,s),depth.Load(pixel,s),1.0);
    return value;
}
