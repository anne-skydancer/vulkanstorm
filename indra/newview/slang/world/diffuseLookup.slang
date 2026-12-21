// SPDX-License-Identifier: GPL-3.0-or-later
// Slots must be flat per primitive. A texture array indexed by a varying
// would require nonuniform indexing and a different resource layout.
#if CHANNELS < 1 || CHANNELS > 4
#error Unsupported viewer texture count
#endif
[[vk::binding(0, 0)]] Sampler2D<float4> tex0;
#if CHANNELS >= 2
[[vk::binding(1, 0)]] Sampler2D<float4> tex1;
#endif
#if CHANNELS >= 3
[[vk::binding(2, 0)]] Sampler2D<float4> tex2;
#endif
#if CHANNELS >= 4
[[vk::binding(3, 0)]] Sampler2D<float4> tex3;
#endif

float4 diffuseLookup(float2 uv, int slot)
{
#if CHANNELS == 1
    return tex0.Sample(uv);
#else
    if (slot == 0) return tex0.Sample(uv);
    if (slot == 1) return tex1.Sample(uv);
#if CHANNELS >= 3
    if (slot == 2) return tex2.Sample(uv);
#endif
#if CHANNELS >= 4
    if (slot == 3) return tex3.Sample(uv);
#endif
    return float4(1, 0, 1, 1);
#endif
}

[shader("fragment")]
float4 checkDiffuse(float2 uv : TEXCOORD0, nointerpolation int slot : TEXCOORD1) : SV_Target0
{
    return diffuseLookup(uv, slot);
}
