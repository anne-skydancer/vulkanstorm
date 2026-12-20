// SPDX-License-Identifier: GPL-3.0-or-later
struct Input
{
    [[vk::location(0)]] float4 position : POSITION;
    [[vk::location(1)]] float4 normal : NORMAL;
    [[vk::location(2)]] float4 tangent : TANGENT;
    [[vk::location(3)]] float4 weights : BLENDWEIGHT;
    [[vk::location(4)]] float4 uv : TEXCOORD0;
    [[vk::location(5)]] float4 originalPosition : TEXCOORD1;
    [[vk::location(6)]] float4 originalNormal : TEXCOORD2;
    [[vk::location(7)]] float4 tint : COLOR0;
    [[vk::location(8)]] float4 glow : COLOR1;
    [[vk::location(9)]] float4 originalTangent : TEXCOORD3;
};

struct Result
{
    float4 clip : SV_Position;
    [[vk::location(0)]] float4 world : TEXCOORD0;
    [[vk::location(1)]] float4 normal : TEXCOORD1;
    [[vk::location(2)]] float4 tangent : TEXCOORD2;
    [[vk::location(3)]] float4 weights : TEXCOORD3;
    [[vk::location(4)]] float4 uv01 : TEXCOORD4;
    [[vk::location(5)]] float4 uv2 : TEXCOORD5;
    [[vk::location(6)]] float4 tint : TEXCOORD6;
    [[vk::location(7)]] float4 glow : TEXCOORD7;
    [[vk::location(8)]] float4 shadow : TEXCOORD8;
    [[vk::location(9)]] float4 eye : TEXCOORD9;
    [[vk::location(10)]] float4 viewNormal : TEXCOORD10;
    [[vk::location(11)]] float4 viewTangent : TEXCOORD11;
    [[vk::location(12)]] float4 combined : TEXCOORD12;
};

float dot3(float3 a, float3 b)
{
    precise float3 product = a * b;
    precise float result = (product.x + product.y) + product.z;
    return result;
}

float2 planar(float3 p, float3 n)
{
    float3 b = abs(n.x) >= 0.5 ? float3(0, n.x < 0 ? -1 : 1, 0)
                               : float3(n.y > 0 ? -1 : 1, 0, 0);
    precise float3 t = cross(b, n);
    precise float2 projected = float2(1 + (dot3(b, p) * 2 - 0.5), -(dot3(t, p) * 2 - 0.5));
    return projected;
}
