// SPDX-License-Identifier: GPL-3.0-or-later
// These are the blended local lamp casters only. A mask's minimum comes
// before vertex alpha. PBR colour factors arrive in linear space.
#define TINT_PRODUCER 1
#include "../lampTransmission.slang"

cbuffer TintSettings
{
    float3 tintFace;
#if !PBR
    float minimum_alpha;
#endif
};
#if PBR
Sampler2D diffuseMap;
#else
// The viewer supplies an indexed texture switch, with its own declaration.
float4 indexedDiffuse(float2 uv) { __intrinsic_asm "diffuseLookup($0)"; }
#endif

[shader("fragment")]
float4 writeTint(float2 vary_texcoord0 : TEXCOORD0, float4 vertex_color : COLOR,
                 float4 clip : SV_Position) : SV_Target
{
#if PBR
    float4 surface = diffuseMap.Sample(vary_texcoord0);
    surface.a *= vertex_color.a;
    float3 factor = vertex_color.rgb;
#else
    float4 surface = indexedDiffuse(vary_texcoord0);
    if (surface.a < minimum_alpha) discard;
    surface *= vertex_color;
    float3 factor = 1;
#endif
    if (surface.a < .05) discard;
    if (surface.a < .95)
    {
        recordTint(uint(tintFace.x), uint2(clip.xy - tintFace.yz), clip.z, surface, factor);
        discard;
    }
    return 1;
}
