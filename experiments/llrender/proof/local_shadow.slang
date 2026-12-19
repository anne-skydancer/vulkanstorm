// SPDX-License-Identifier: GPL-3.0-or-later
// Shared by the static solid, cutout and transmission lamp passes.
uniform float4x4 modelview_matrix;
uniform float4x4 projection_matrix;

[shader("vertex")]
float4 localShadow(float3 position : POSITION) : SV_Position
{
    precise float4 lamp = mul(modelview_matrix, float4(position, 1));
    precise float4 clip = mul(projection_matrix, lamp);
    return clip;
}
