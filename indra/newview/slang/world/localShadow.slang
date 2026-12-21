// SPDX-License-Identifier: GPL-3.0-or-later
import position;

struct StaticLamp : IEyePosition
{
    Columns modelView;
    Columns projection;

    float4 eyePosition(float3 position)
    {
        return modelView.apply(float4(position, 1));
    }
};

[[vk::binding(4, 0)]] ConstantBuffer<StaticLamp> lamp;

[shader("vertex")]
float4 localShadow([[vk::location(0)]] float3 point : POSITION) : SV_Position
{
    StaticLamp draw = lamp;
    return projectWorld(draw.projection, draw, point);
}
