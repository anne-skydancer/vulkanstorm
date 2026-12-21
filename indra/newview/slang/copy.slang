// SPDX-License-Identifier: GPL-3.0-or-later
import fullscreen;

[[vk::binding(0, 0)]] Sampler2D<float4> diffuseMap;
[[vk::binding(1, 0)]] Sampler2D<float> depthMap;

[shader("vertex")]
ScreenPoint copyVertex(float3 position : POSITION)
{
    return screenPoint(position);
}

// Implicit derivatives select the source mip during texture downsampling.
[shader("fragment")]
float4 copyColor(ScreenPoint point) : SV_Target
{
    return diffuseMap.Sample(point.uv);
}

[shader("fragment")]
float4 copyDepth(ScreenPoint point, out float depth : SV_Depth) : SV_Target
{
    depth = depthMap.Sample(point.uv);
    return diffuseMap.Sample(point.uv);
}
