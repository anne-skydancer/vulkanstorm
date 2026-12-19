// SPDX-License-Identifier: GPL-3.0-or-later
// First live rigid range. The instance stream carries the column-major
// transforms of this display. Keep the two position steps distinct.
struct Vertex
{
    [[vk::location(0)]] float4 position : POSITION;
    [[vk::location(1)]] float4 model0 : TEXCOORD0;
    [[vk::location(2)]] float4 model1 : TEXCOORD1;
    [[vk::location(3)]] float4 model2 : TEXCOORD2;
    [[vk::location(4)]] float4 model3 : TEXCOORD3;
    [[vk::location(5)]] float4 view0 : TEXCOORD4;
    [[vk::location(6)]] float4 view1 : TEXCOORD5;
    [[vk::location(7)]] float4 view2 : TEXCOORD6;
    [[vk::location(8)]] float4 view3 : TEXCOORD7;
    [[vk::location(9)]] float4 proj0 : TEXCOORD8;
    [[vk::location(10)]] float4 proj1 : TEXCOORD9;
    [[vk::location(11)]] float4 proj2 : TEXCOORD10;
    [[vk::location(12)]] float4 proj3 : TEXCOORD11;
};

[shader("vertex")]
float4 project(Vertex v) : SV_Position
{
    precise float4 world = mul(v.position, float4x4(v.model0,v.model1,v.model2,v.model3));
    precise float4 eye = mul(world, float4x4(v.view0,v.view1,v.view2,v.view3));
    precise float4 clip = mul(eye, float4x4(v.proj0,v.proj1,v.proj2,v.proj3));
    return clip;
}

[shader("fragment")]
float4 coverage() : SV_Target { return float4(1,1,1,1); }
