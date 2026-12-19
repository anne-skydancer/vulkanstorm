// SPDX-License-Identifier: GPL-3.0-or-later
import coverage;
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

[shader("fragment")]
uint mark(Raster r, uint primitive : SV_PrimitiveID) : SV_Coverage {
    return coverage8(masks,r.rgba.a,uint2(r.position.xy),r.identity,primitive);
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
