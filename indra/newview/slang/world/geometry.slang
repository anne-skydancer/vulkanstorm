// SPDX-License-Identifier: GPL-3.0-or-later
import position;

struct Frame
{
    Columns projection;
};

struct StaticDraw : IEyePosition
{
    Columns modelView;
    uint4 keys;  // x: nonzero coverage tag. yzw: reserved.

    float4 eyePosition(float3 position)
    {
        return modelView.apply(float4(position, 1));
    }
};

[[vk::binding(4, 0)]] ConstantBuffer<Frame> frame;
[[vk::binding(5, 0)]] StructuredBuffer<StaticDraw> draws;

struct Raster
{
    precise float4 clip : SV_Position;
    [[vk::location(0)]] nointerpolation uint tag : TEXCOORD0;
};

[shader("vertex")]
Raster worldVertex([[vk::location(0)]] float3 point : POSITION, uint first : SV_StartInstanceLocation)
{
    // One instance per command. The firstInstance index survives a batch
    // split or reorder, unlike the draw's ordinal within the current call.
    StaticDraw draw = draws[first];
    Raster result;
    result.clip = projectWorld(frame.projection, draw, point);
    result.tag = draw.keys.x;
    return result;
}

[shader("fragment")]
uint worldCoverage([[vk::location(0)]] nointerpolation uint tag : TEXCOORD0) : SV_Target
{
    return tag;
}
