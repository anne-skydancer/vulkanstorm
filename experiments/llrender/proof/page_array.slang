// SPDX-License-Identifier: GPL-3.0-or-later
// Optional vertex-layer path. One instance per requested page.
#include "point.slang"

struct LayerHit {
    float4 position : SV_Position;
    float3 tint : TEXCOORD0;
    nointerpolation uint2 destination : TEXCOORD1;
    uint layer : SV_RenderTargetArrayIndex;
};

[shader("vertex")]
LayerHit layeredVertex(float3 p : POSITION, float3 t : COLOR, uint4 address : TEXCOORD0) {
    LayerHit o;
    o.position = clipPoint(p,address.x);
    o.tint = t;
    o.destination = address.yz;
    o.layer = address.y;
    return o;
}

[shader("vertex")]
LayerHit clearLayer(float3 p : POSITION, float3 t : COLOR, uint4 address : TEXCOORD0) {
    LayerHit o;
    o.position = float4(p.xy,0,1);
    o.tint = t;
    o.destination = address.yz;
    o.layer = address.y;
    return o;
}
