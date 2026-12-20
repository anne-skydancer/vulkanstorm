// SPDX-License-Identifier: GPL-3.0-or-later
// Offline parity probe. One indexed draw per placement. Matrix columns
// are stored as four float4s, as in window_geometry.slang.
import skin;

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

[[vk::binding(0,0)]] StructuredBuffer<float4> data;
static const uint stride = 48;
float4x4 matrixAt(uint k) { return float4x4(data[k], data[k+1], data[k+2], data[k+3]); }

float3 affine(uint k, float3 v)
{
    // Match LLMatrix4a::affineTransformSSE, including its pairwise sum.
    precise float3 world = (v.x * data[k].xyz + v.y * data[k+1].xyz) +
                           (v.z * data[k+2].xyz + data[k+3].xyz);
    return world;
}

float3 rotate3(uint k, float3 v)
{
    precise float3 rotated = (v.x * data[k].xyz + v.y * data[k+1].xyz) + v.z * data[k+2].xyz;
    return rotated;
}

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

float2 transformUV(uint k, float2 uv, uint c)
{
    float4 st = data[k+39+c];
    float co = data[k+37][c], si = data[k+38][c];
    precise float2 p = uv - 0.5;
    precise float2 r = p.x * float2(co, -si) + p.y * float2(si, co);
    precise float2 result = r * st.xy + (st.zw + 0.5);
    return result;
}

void coordinates(Input v, uint k, uint flags, out float4 uv01, out float4 uv2)
{
    float2 uv = v.uv.xy;
    if ((flags & 2) != 0)
        uv = planar(v.originalPosition.xyz * data[k+36].xyz, v.originalNormal.xyz);

    float2 base = uv;
    uint mask = uint(data[k+37].w);
    bool animate = (flags & 4) != 0;
    if (animate)
    {
        precise float2 a = (uv.x * data[k+32].xy + uv.y * data[k+33].xy) + data[k+35].xy;
        base = a;
    }
    else if ((mask & 1) != 0)
        base = transformUV(k, uv, 0);

    uv01 = float4(base, 0, 0);
    uv2 = 0;
    if ((flags & 8) != 0)
    {
        uv01.zw = animate ? base : (mask & 2) != 0 ? transformUV(k, uv, 1) : uv;
        uv2.xy = animate ? base : (mask & 4) != 0 ? transformUV(k, uv, 2) : uv;
    }
    else if (data[k+38].w != 0)
    {
        if (data[k+43].w != 0)
        {
            uv01.zw = v.uv.zw;
            return;
        }
        precise float3 b = cross(v.originalNormal.xyz, v.originalTangent.xyz) * v.originalTangent.w;
        precise float3 dir = -data[k+38].x * v.originalTangent.xyz + data[k+37].x * b;
        precise float3 binormal = normalize(rotate3(k+28, dir));
        precise float2 offset = float2(dot3(data[k+42].xyz, v.originalTangent.xyz),
                                       dot3(data[k+43].xyz, binormal));
        uv01.zw = (animate ? base : uv) + offset;
    }
}

[shader("vertex")]
Result meshVertex(Input v, uint start : SV_StartInstanceLocation)
{
    uint k = start * stride;
    uint flags = uint(data[k+36].w);
    bool rigged = (flags & 1) != 0;
    Result o;
    precise float4 world = float4(rigged ? v.position.xyz : affine(k+24, v.position.xyz), 1);
    o.world = world;
    o.normal = float4(rigged ? v.normal.xyz : rotate3(k+28, v.normal.xyz), 0);
    o.tangent = rigged ? v.tangent : float4(rotate3(k+28, v.tangent.xyz), v.tangent.w);
    o.weights = v.weights;
    o.tint = v.tint;
    o.glow = v.glow;
    coordinates(v, k, flags, o.uv01, o.uv2);

    float4x4 view = matrixAt(k), projection = matrixAt(k+4);
    if (rigged)
    {
        float3 eye, n;
        skinVertex(world.xyz, o.normal.xyz, o.tangent, v.weights, view, projection,
                   eye, n, o.viewTangent, o.clip);
        o.eye = float4(eye, 1);
        o.viewNormal = float4(n, 0);
        o.shadow = skinShadow(world.xyz, v.weights, matrixAt(k+12), matrixAt(k+16));
        o.combined = o.clip;
    }
    else
    {
        precise float4 eye = mul(world, view);
        precise float4 clip = mul(eye, projection);
        precise float4 shadow = mul(world, matrixAt(k+20));
        precise float4 combined = mul(world, matrixAt(k+8));
        o.eye = eye;
        o.clip = clip;
        o.shadow = shadow;
        o.combined = combined;
        float3x3 nm = float3x3(data[k+45].xyz, data[k+46].xyz, data[k+47].xyz);
        precise float3 vn = mul(o.normal.xyz, nm);
        precise float3 vt = mul(o.tangent.xyz, nm);
        o.viewNormal = float4(vn, 0);
        o.viewTangent = float4(vt, o.tangent.w);
    }
    return o;
}
