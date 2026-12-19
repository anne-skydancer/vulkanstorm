// SPDX-License-Identifier: GPL-3.0-or-later
// The command's baseInstance selects a display-local row even when a
// submission is split into several indirect batches. Offsets in bytes.
struct Vertex
{
    [[vk::location(0)]] float4 position : POSITION;
};
struct Transform { float4 c0, c1, c2, c3; };
struct State
{
    Transform model;       // 0
    Transform view;        // 64
    Transform projection;  // 128
    float4 tint;           // 192
    uint4 keys;            // 208: material slot, texture slot, draw ID, pass
};
[[vk::binding(0,0)]] StructuredBuffer<State> states;

float4x4 columns(Transform t) { return float4x4(t.c0, t.c1, t.c2, t.c3); }

[shader("vertex")]
float4 project(Vertex v, uint start : SV_StartInstanceLocation,
               [[vk::location(0)]] out nointerpolation float4 tint : COLOR0) : SV_Position
{
    State d = states[start];
    precise float4 world = mul(v.position, columns(d.model));
    precise float4 eye = mul(world, columns(d.view));
    precise float4 clip = mul(eye, columns(d.projection));
    tint = d.keys.z == 0xffffffffu ? float4(1,0,1,1) : d.tint;
    return clip;
}

[shader("fragment")]
float4 coverage([[vk::location(0)]] nointerpolation float4 tint : COLOR0) : SV_Target
{
    return tint;
}
