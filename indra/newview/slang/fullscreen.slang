// SPDX-License-Identifier: GPL-3.0-or-later

// Keep the viewer's clip-space triangle and texture downsample geometry.
// Neither the input z nor the interpolation depends on the selected copy.
public struct ScreenPoint
{
    public float4 clip : SV_Position;
    public float2 uv : TEXCOORD0;
};

public ScreenPoint screenPoint(float3 position)
{
    ScreenPoint result;
    result.clip = float4(position, 1.0);
    result.uv = position.xy * 0.5 + 0.5;
    return result;
}
