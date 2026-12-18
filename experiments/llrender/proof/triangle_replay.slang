// SPDX-License-Identifier: GPL-3.0-or-later
// Opaque work proxy. Poses are already skinned in the captured local frame.
struct Face {
    float4 origin;
    float4 right;
    float4 up;
    float4 front;
};
[[vk::binding(0,0)]] StructuredBuffer<Face> projections;

struct Hit {
    float4 clip : SV_Position;
    uint layer : SV_RenderTargetArrayIndex;
};

float4 project(float3 position, uint layer) {
    Face face = projections[layer];
    float3 ray = position - face.origin.xyz;
    float d = dot(face.front.xyz, ray);
    float n = face.origin.w, f = face.front.w;
    return float4(dot(face.right.xyz,ray), dot(face.up.xyz,ray), n*(f-d)/(f-n), d);
}

[shader("vertex")]
Hit cast(float3 position : POSITION, uint layer : TEXCOORD0) {
    Hit hit;
    hit.clip = project(position,layer);
    hit.layer = layer;
    return hit;
}

[[vk::binding(5,0)]] RWStructuredBuffer<float4> samples;

[shader("vertex")]
float4 inspect(float3 position : POSITION, uint layer : TEXCOORD0, uint index : TEXCOORD1) : SV_Position {
    float4 p = project(position,layer);
    samples[layer*512 + index] = p;
    return p;
}

[shader("fragment")]
void solid() {}
