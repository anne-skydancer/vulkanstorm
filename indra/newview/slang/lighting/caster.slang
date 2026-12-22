// SPDX-License-Identifier: GPL-3.0-or-later
// Share the exact split eye-space projection of the standalone local
// shadow stage. The viewer supplies named uniforms for its two matrices.
#include "../world/localShadow.slang"

#if TEXTURED
cbuffer Surface
{
    float4x4 texture_matrix0;
#if MASK
    float shadow_target_width;
#endif
#if PBR
    float4 texture_base_color_transform[2];
#endif
};
#endif

struct Caster
{
    float4 clip : SV_Position;
#if TEXTURED
    float2 vary_texcoord0 : TEXCOORD0;
#endif
#if MASK
    float4 post_pos : TEXCOORD1;
    float target_pos_x : TEXCOORD2;
    float4 vertex_color : COLOR;
#endif
};

void passIndex() { __intrinsic_asm "passTextureIndex"; }
float2 transformUV(float2 uv, float4 mapping[2], float4x4 animation)
{
    __intrinsic_asm "texture_transform";
}

[shader("vertex")]
Caster localCaster(float3 position : POSITION
#if TEXTURED
                  , float2 texcoord0 : TEXCOORD0
#endif
#if MASK
                  , float4 diffuse_color : COLOR
#endif
)
{
    Caster result;
    result.clip = localShadow(position);
#if MASK
    __requirePrelude("void passTextureIndex();");
    result.post_pos = result.clip;
    result.target_pos_x = .5 * (shadow_target_width - 1.) * result.clip.x;
    result.vertex_color = diffuse_color;
    passIndex();
#endif
#if PBR
    __requirePrelude("vec2 texture_transform(vec2, vec4[2], mat4);");
    result.vary_texcoord0 = transformUV(texcoord0, texture_base_color_transform, texture_matrix0);
#elif TEXTURED
    result.vary_texcoord0 = mul(float4(texcoord0, 0, 1), texture_matrix0).xy;
#endif
    return result;
}
