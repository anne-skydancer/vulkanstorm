// SPDX-License-Identifier: GPL-3.0-or-later
#include "../lampContact.slang"
#include "screen.slang"

cbuffer Contact
{
#if PACKET
    float4 lampData[352];
#else
    float3 proj_shadow_origin;
#endif
    float4x4 projection_matrix;
    float spot_shadow_reach;
};

Visibility sampleUnmodified(float3 p, float3 n, float2 uv)
{
    __intrinsic_asm "sampleProjectorShadow($0, $1, $2)";
}

// Evaluate the original receiver once. Preserve all three channels of
// the packet's transmission and apply the same attenuation to each.
Visibility sampleLampWithContact(float3 pos, float3 norm, float2 screen)
{
    __requirePrelude("vec4 getPosition(vec2);");
    __requirePrelude("vec3 shadowReceiverGeometry(vec2, vec3, vec3, vec3, out float);");
#if PACKET
    __requirePrelude("flat in int lampOffset;");
    __requirePrelude("vec3 sampleProjectorShadow(vec3, vec3, vec2);");
    float3 origin = lampData[packetStart() + 9].xyz;
#else
    __requirePrelude("float sampleProjectorShadow(vec3, vec3, vec2);");
    float3 origin = proj_shadow_origin;
#endif
    Visibility visibility = sampleUnmodified(pos, norm, screen);
    float z = -pos.z;
    float3 rgb = float3(visibility);
    if (z <= .1 || z >= 18 || max(max(rgb.r, rgb.g), rgb.b) <= .05) return visibility;

    float3 ray = origin - pos;
    float distanceToLamp = length(ray);
    float4 window = contactWindow(z, distanceToLamp);
    float reach = spot_shadow_reach > 1 ? spot_shadow_reach : 128;
    float fade = saturate((reach - length(pos)) / (.2 * reach));
    if (window.x <= .01 || fade <= 0) return visibility;

    float3 direction = ray / distanceToLamp;
    float slope;
    float3 normal = receiverGeometry(screen, pos, norm, direction, slope);
    float strength = fade * contactStrength(z, dot(normal, direction));
    if (strength <= 0) return visibility;

    float3 start = pos + normal * window.y;
    float3 stepVector = direction * (window.x / 8);
    float phase = contactPhase(pixelCoord());
    float occlusion = 0;
    for (int i = 0; i < 8; ++i)
    {
        float3 p = start + stepVector * (float(i) + phase);
        float4 clip = mul(float4(p, 1), projection_matrix);
        if (clip.w <= 0) break;
        float2 uv = .5 * (clip.xy / clip.w) + .5;
        if (any(uv < .002) || any(uv > .998)) break;
        occlusion = max(occlusion, contactHit(readPosition(uv).z - p.z, window));
        if (occlusion > .99) break;
    }
    return visibility * (1 - strength * occlusion);
}

[shader("fragment")]
Visibility checkContact(float3 p : TEXCOORD0, float3 n : TEXCOORD1, float2 uv : TEXCOORD2) : SV_Target
{
    return sampleLampWithContact(p, n, uv);
}
