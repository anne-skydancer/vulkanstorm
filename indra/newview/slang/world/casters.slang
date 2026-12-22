// SPDX-License-Identifier: GPL-3.0-or-later
#include "surfaceDraw.slang"

// Keep the solar and local-light paths distinct. The directional caster
// receives a precomposed transform for static meshes. The local program
// already has its own precision and projector-plane contract.
float4 caster(float3 point)
{
#ifdef HAS_SKIN
    float4 eye = mul(float4(point, 1), surfaceView());
    return mul(eye, draw.projection_matrix);
#else
    return mul(float4(point, 1), draw.modelview_projection_matrix);
#endif
}

[shader("vertex")]
float4 shadowV(float3 position : POSITION) : SV_Position
{
    return caster(position);
}

[shader("vertex")]
float4 shadowCubeV(float3 position : POSITION) : SV_Position
{
    return caster(position * draw.box_size + draw.box_center);
}

[shader("vertex")]
float4 treeShadowV(float3 position : POSITION, float2 texcoord0 : TEXCOORD0,
                   out float2 vary_texcoord0 : TEXCOORD0) : SV_Position
{
    vary_texcoord0 = animated(texcoord0);
    return caster(position);
}

[shader("vertex")]
float4 shadowAlphaMaskV(float3 position : POSITION, float4 diffuse_color : COLOR, float2 texcoord0 : TEXCOORD0,
                        out float4 post_pos : TEXCOORD0, out float target_pos_x : TEXCOORD1,
                        out float4 vertex_color : COLOR, out float2 vary_texcoord0 : TEXCOORD2) : SV_Position
{
    float4 clip = caster(position);
    target_pos_x = 0.5 * (draw.shadow_target_width - 1) * clip.x;
    post_pos = clip;
    forwardIndex();
#ifdef GLTF_MASK
    vary_texcoord0 = textureUV(texcoord0, draw.texture_base_color_transform, draw.texture_matrix0);
#else
    vary_texcoord0 = animated(texcoord0);
#endif
    vertex_color = diffuse_color;
    return clip;
}

[shader("vertex")]
float4 avatarShadowV(float3 position : POSITION) : SV_Position
{
    return mul(avatarEye(avatarSkin(), float4(position, 1)), draw.projection_matrix);
}

[shader("vertex")]
float4 avatarAlphaShadowV(float3 position : POSITION, float2 texcoord0 : TEXCOORD0,
                          out float pos_w : TEXCOORD0, out float target_pos_x : TEXCOORD1,
                          out float2 vary_texcoord0 : TEXCOORD2) : SV_Position
{
    float4 eye = avatarEye(avatarSkin(), float4(position, 1));
    float4 clip = mul(eye, draw.projection_matrix);
    pos_w = clip.w;
    target_pos_x = 0.5 * (draw.shadow_target_width - 1) * clip.x;
    vary_texcoord0 = animated(texcoord0);
    forwardIndex();
    return clip;
}
