// SPDX-License-Identifier: GPL-3.0-or-later
// Chapter 68. Current visibility survives both a previous-frame miss
// and a missing palette. Only the motion record rejects that history.
#include "motion_atomic.slang"

[[vk::binding(5,0)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> observed;

struct Sample
{
    float4 pixel : SV_Position;
    [[vk::location(2)]] float4 previous : TEXCOORD2;
    [[vk::location(3)]] nointerpolation float4 info : COLOR0;
    [[vk::location(4)]] nointerpolation float2 size : TEXCOORD3;
    uint mask : SV_Coverage;
};

[shader("fragment")]
[earlydepthstencil]
float4 recordSheet(Sample s) : SV_Target
{
    float a = s.info.x;
    if (!(a > 0) || a > 1) discard;
    int2 p = int2(s.pixel.xy);
    uint slot = uint(s.info.y);
    if (slot >= 3)
        InterlockedOr(observed[p],0x80000000u);
    else
    {
        uint bits = (s.mask & 255) << (slot * 8);
        uint prior;
        InterlockedOr(observed[p],bits | 0x40000000u,prior);
        if ((prior & bits) != 0) InterlockedOr(observed[p],0x80000000u);
    }
    uint2 packed = 0;
    if (slot < 3 && s.info.z == 1 && s.previous.w > 0 &&
        all((asuint(s.previous) & 0x7f800000u) != 0x7f800000u))
    {
        float3 ndc = s.previous.xyz / s.previous.w;
        if (all(ndc >= -1) && all(ndc.xy < 1) && ndc.z <= 1)
            packed = encode(float4((ndc.xy * .5 + .5) * s.size - s.pixel.xy, 0, 1));
    }
    mergeAxis(int3(p,0), packed.x);
    mergeAxis(int3(p,1), packed.y);
    return float4(0,0,0,a);
}
