// SPDX-License-Identifier: GPL-3.0-or-later
// The existing fixed, moving or native glTF position producer is given
// one private name before this entry is attached. It writes gl_Position
// and every original varying. Leave clip depth and w unchanged.
[[vk::binding(0, 0)]] cbuffer LampClip
{
#if MOVING
    float4 view[4];
#endif
    float3 lampLens;
};
void project() { __intrinsic_asm "projectLampCaster"; }
float2 projectedXY() { __intrinsic_asm "gl_Position.xy"; }

[shader("vertex")]
float clipLens() : SV_ClipDistance0
{
    project();
    return dot(lampLens.xy, projectedXY()) + lampLens.z;
}
