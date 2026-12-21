// SPDX-License-Identifier: GPL-3.0-or-later
// Share the exact light transform with the solid caster. No texture accesses
// on unmasked triangles in a mixed draw. Unit 12 belongs to the MSAA resolve.
#include "lamp.slang"

struct WornVertex {
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] nointerpolation float2 rule : TEXCOORD1;
};

[shader("vertex")]
WornVertex wornCast(float3 p : POSITION, float4 material : TEXCOORD0) {
    WornVertex output;
    output.position = proxyCast(p);
    output.uv = material.xy;
    output.rule = material.zw;
    return output;
}

// Constant sampler indices work across GL drivers even when two adjacent
// triangles in the same multi-draw refer to different worn materials.
[[vk::binding(1, 0)]] Sampler2D<float4> diffuse1;
[[vk::binding(2, 0)]] Sampler2D<float4> diffuse2;
[[vk::binding(3, 0)]] Sampler2D<float4> diffuse3;
[[vk::binding(4, 0)]] Sampler2D<float4> diffuse4;
[[vk::binding(5, 0)]] Sampler2D<float4> diffuse5;
[[vk::binding(6, 0)]] Sampler2D<float4> diffuse6;
[[vk::binding(7, 0)]] Sampler2D<float4> diffuse7;
[[vk::binding(8, 0)]] Sampler2D<float4> diffuse8;
[[vk::binding(9, 0)]] Sampler2D<float4> diffuse9;
[[vk::binding(10, 0)]] Sampler2D<float4> diffuse10;
[[vk::binding(11, 0)]] Sampler2D<float4> diffuse11;

[shader("fragment")]
void wornDepth([[vk::location(0)]] float2 uv : TEXCOORD0,
               [[vk::location(1)]] nointerpolation float2 rule : TEXCOORD1) {
    float alpha;
    switch (uint(rule.y)) {
        case 1: alpha = diffuse1.SampleLevel(uv, 0).a; break;
        case 2: alpha = diffuse2.SampleLevel(uv, 0).a; break;
        case 3: alpha = diffuse3.SampleLevel(uv, 0).a; break;
        case 4: alpha = diffuse4.SampleLevel(uv, 0).a; break;
        case 5: alpha = diffuse5.SampleLevel(uv, 0).a; break;
        case 6: alpha = diffuse6.SampleLevel(uv, 0).a; break;
        case 7: alpha = diffuse7.SampleLevel(uv, 0).a; break;
        case 8: alpha = diffuse8.SampleLevel(uv, 0).a; break;
        case 9: alpha = diffuse9.SampleLevel(uv, 0).a; break;
        case 10: alpha = diffuse10.SampleLevel(uv, 0).a; break;
        case 11: alpha = diffuse11.SampleLevel(uv, 0).a; break;
        default: return;
    }
    if (alpha < rule.x) discard;
}
