// SPDX-License-Identifier: GPL-3.0-or-later

// Terrain UVs describe planes, not the unit texture square used by a prim.
// Reverse the coordinate sign about the origin around the KHR transform.
float2 khrUV(float2 uv, float2 scale, float angle, float2 offset)
{
    float3x3 stretch = float3x3(scale.x, 0, 0, 0, scale.y, 0, 0, 0, 1);
    float3x3 rotate = float3x3(cos(angle), -sin(angle), 0, sin(angle), cos(angle), 0, 0, 0, 1);
    float3x3 shift = float3x3(1, 0, 0, 0, 1, 0, offset.x, offset.y, 1);
    precise float3x3 transform = mul(stretch, mul(rotate, shift));
    return mul(float3(uv, 1), transform).xy;
}

float2 terrainUV(float2 uv, float4 mapping[2])
{
    uv.y = -uv.y;
    uv = khrUV(uv, mapping[0].xy, mapping[0].z, mapping[1].xy);
    uv.y = -uv.y;
    return uv;
}

float4 terrainBasis(float4 tangent, float3 normal, float4 mapping[2])
{
    // Terrain has no texture animation. Retain the signed scale and allow
    // the caller to normalize after applying the inverse tangent rotation.
    float angle = -mapping[0].z;
    float2 direction = sign(mapping[0].xy);
    float2 axes = float2(cos(angle), -sin(angle)) * direction;
    axes.x += 1.0 - abs(sign(sign(axes.x) + 0.5 * sign(axes.y)));
    float3 bitangent = tangent.w * cross(normal, tangent.xyz);
    return float4(axes.x * tangent.xyz + (-axes.y) * bitangent,
                  tangent.w * (direction.x * direction.y));
}

// Compilation driver for the two terrain exports. Regular PBR exports
// come from the portable entry in pbrVertex.slang.
[shader("vertex")]
float4 checkTerrain([[vk::location(0)]] float4 tangent : TANGENT,
                    [[vk::location(1)]] float3 normal : NORMAL,
                    [[vk::location(2)]] float2 uv : TEXCOORD0,
                    [[vk::location(3)]] float4 scaleAngle : TEXCOORD1,
                    [[vk::location(4)]] float4 offset : TEXCOORD2) : SV_Position
{
    float4 mapping[2] = {scaleAngle, offset};
    return terrainBasis(tangent, normal, mapping) + float4(terrainUV(uv, mapping), 0, 0);
}
