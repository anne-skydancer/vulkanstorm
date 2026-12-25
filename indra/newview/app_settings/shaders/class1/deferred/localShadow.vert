// SPDX-License-Identifier: GPL-3.0-or-later
// Generated from Slang (local_shadow.slang, kept under the tag archive/llrender-redesign/2026-12-23); maintained here as GLSL until the "Slang only" work
uniform mat4 modelview_matrix;
uniform mat4 projection_matrix;
in vec3 position;

#if defined(LOCAL_TREE) || defined(LOCAL_MASK)
uniform mat4 texture_matrix0;
in vec2 texcoord0;
out vec2 vary_texcoord0;
#endif
#ifdef LOCAL_MASK
uniform float shadow_target_width;
in vec4 diffuse_color;
out vec4 post_pos;
out float target_pos_x;
out vec4 vertex_color;
void passTextureIndex();
#endif
#ifdef LOCAL_PBR
uniform vec4 texture_base_color_transform[2];
vec2 texture_transform(vec2 uv, vec4 transform[2], mat4 animation);
#endif

void main()
{
    precise vec4 lamp_0 = (((vec4(position, 1.0)) * (transpose(modelview_matrix))));
    precise vec4 clip_0 = (((lamp_0) * (transpose(projection_matrix))));
    gl_Position = clip_0;

#ifdef LOCAL_MASK
    post_pos = gl_Position;
    target_pos_x = 0.5 * (shadow_target_width - 1.0) * gl_Position.x;
    vertex_color = diffuse_color;
    passTextureIndex();
#endif
#ifdef LOCAL_PBR
    vary_texcoord0 = texture_transform(texcoord0, texture_base_color_transform, texture_matrix0);
#elif defined(LOCAL_MASK) || defined(LOCAL_TREE)
    vary_texcoord0 = (texture_matrix0 * vec4(texcoord0, 0, 1)).xy;
#endif
}
