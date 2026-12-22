// SPDX-License-Identifier: GPL-3.0-or-later
// These symbols belong to separately linked viewer objects. The driver
// entry that reaches them is stripped only for a library shader.
float4 readPosition(float2 uv)
{
    __intrinsic_asm "getPosition($0)";
}
float3 receiverGeometry(float2 uv, float3 p, float3 n, float3 l, out float slope)
{
    __intrinsic_asm "shadowReceiverGeometry($0, $1, $2, $3, $4)";
}
float2 pixelCoord()
{
    __intrinsic_asm "gl_FragCoord.xy";
}
#if PACKET
#define Visibility float3
int packetStart()
{
    __intrinsic_asm "(lampOffset)";
}
#else
#define Visibility float
#endif
