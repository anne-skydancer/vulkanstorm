// SPDX-License-Identifier: GPL-3.0-or-later
struct Vertex
{
    float4 pixel : SV_Position;
    [[vk::location(0)]] float4 previous : TEXCOORD0;
    [[vk::location(1)]] float3 uv : TEXCOORD1;
    [[vk::location(2)]] nointerpolation float4 material : COLOR0;
    [[vk::location(3)]] nointerpolation float2 size : TEXCOORD2;
};
