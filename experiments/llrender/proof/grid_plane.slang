// SPDX-License-Identifier: GPL-3.0-or-later
import "../shaders/receiver_plane.slang";
[shader("fragment")]
float4 checkPlane(float4 a : TEXCOORD0, float4 b : TEXCOORD1) : SV_Target
{
    float2 g = solidSlope(a.xy, a.z);
    return float4(g, solidLimit(g, a.w, b.x, b.y, b.z), 1.0);
}
