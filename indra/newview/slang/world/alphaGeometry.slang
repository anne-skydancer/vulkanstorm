// SPDX-License-Identifier: GPL-3.0-or-later
#include "surfaceDraw.slang"

// Opaque HUDs are unlit, use their supplied clip matrix, and do not
// interpolate the two texture coordinates at the centroid.
[shader("vertex")]
float4 hudOpaqueV(float3 position : POSITION, float4 diffuse_color : COLOR, float2 texcoord0 : TEXCOORD0,
                  out float2 base_color_texcoord : TEXCOORD0, out float2 emissive_texcoord : TEXCOORD1,
                  out float4 vertex_color : COLOR) : SV_Position
{
    base_color_texcoord = textureUV(texcoord0, draw.texture_base_color_transform, draw.texture_matrix0);
    emissive_texcoord = textureUV(texcoord0, draw.texture_emissive_transform, draw.texture_matrix0);
    vertex_color = diffuse_color;
    precise float4 clip = mul(float4(position, 1), draw.modelview_projection_matrix);
    return clip;
}

// The system avatar, the mesh skin and a static surface use different
// spaces for the depth supplied to the alpha-lighting pass.
[shader("vertex")]
float4 alphaV(float3 position : POSITION, float3 normal : NORMAL, float2 texcoord0 : TEXCOORD0,
#ifdef USE_VERTEX_COLOR
              float4 diffuse_color : COLOR, out centroid float4 vertex_color : COLOR,
#endif
              out centroid float3 vary_fragcoord : TEXCOORD0,
              out centroid float3 vary_position : TEXCOORD1, out centroid float3 vary_norm : TEXCOORD2,
              out centroid float2 vary_texcoord0 : TEXCOORD3) : SV_Position
{
    float4 point = float4(position, 1);
#if defined(IS_AVATAR_SKIN) && !defined(HAS_SKIN)
    float4x4 skin = avatarSkin();
    // Keep the precision on the row products. A precise caller alone
    // permits Mesa to contract dot products inside a helper.
    precise float4 eye = float4(dot(skin[0], point), dot(skin[1], point), dot(skin[2], point), 1);
    vary_norm = avatarDirection(skin, normal);
#else
    float4x4 view = surfaceView();
    precise float4 eye = mul(point, view);
#ifdef HAS_SKIN
    vary_norm = normalize(mul(float4(position + normal, 1), view).xyz - eye.xyz);
#else
    vary_norm = normalize(mul(normal, draw.normal_matrix));
#endif
#endif
    precise float4 clip = mul(eye, draw.projection_matrix);
#ifdef USE_INDEXED_TEX
    forwardIndex();
#endif
#ifdef USE_VERTEX_COLOR
    vertex_color = diffuse_color;
#endif
    vary_texcoord0 = animated(texcoord0);
    vary_position = eye.xyz;
#if defined(IS_AVATAR_SKIN) && !defined(HAS_SKIN)
    vary_fragcoord = eye.xyz + float3(0, 0, draw.near_clip);
#else
    vary_fragcoord = clip.xyz + float3(0, 0, draw.near_clip);
#endif
    return clip;
}

[shader("vertex")]
float4 pbralphaV(float3 position : POSITION, float4 diffuse_color : COLOR, float2 texcoord0 : TEXCOORD0,
#ifndef IS_HUD
                 float3 normal : NORMAL, float4 tangent : TANGENT,
                 out centroid float3 vary_tangent : TEXCOORD1, out nointerpolation float vary_sign : TEXCOORD2,
                 out centroid float3 vary_normal : TEXCOORD3, out centroid float3 vary_fragcoord : TEXCOORD4,
                 out centroid float2 normal_texcoord : TEXCOORD5,
                 out centroid float2 metallic_roughness_texcoord : TEXCOORD6,
#endif
                 out centroid float3 vary_position : TEXCOORD0, out centroid float4 vertex_color : COLOR,
                 out centroid float2 base_color_texcoord : TEXCOORD7,
                 out centroid float2 emissive_texcoord : TEXCOORD8) : SV_Position
{
    float4x4 anim = draw.texture_matrix0;
    base_color_texcoord = textureUV(texcoord0, draw.texture_base_color_transform, anim);
    emissive_texcoord = textureUV(texcoord0, draw.texture_emissive_transform, anim);
    vertex_color = diffuse_color;
#ifdef IS_HUD
    precise float4 clip = mul(float4(position, 1), draw.modelview_projection_matrix);
    vary_position = clip.xyz;
    return clip;
#else
    SurfacePosition s = surfacePoint(position, true);
    vary_position = s.eye;
    vary_fragcoord = s.clip.xyz;
    normal_texcoord = textureUV(texcoord0, draw.texture_normal_transform, anim);
    metallic_roughness_texcoord = textureUV(texcoord0, draw.texture_metallic_roughness_transform, anim);
    float3 n = normalize(vectorAt(s, position, normal));
    float3 t = vectorAt(s, position, tangent.xyz);
    float4 basis = textureBasis(float4(t, tangent.w), n, draw.texture_normal_transform, anim);
    vary_tangent = normalize(basis.xyz);
    vary_sign = basis.w;
    vary_normal = n;
    return s.clip;
#endif
}

[shader("vertex")]
float4 pbrglowV(float3 position : POSITION, float4 emissive : COLOR, float2 texcoord0 : TEXCOORD0,
                out centroid float4 vertex_emissive : COLOR, out centroid float2 base_color_texcoord : TEXCOORD0,
                out centroid float2 emissive_texcoord : TEXCOORD1) : SV_Position
{
    base_color_texcoord = textureUV(texcoord0, draw.texture_base_color_transform, draw.texture_matrix0);
    emissive_texcoord = textureUV(texcoord0, draw.texture_emissive_transform, draw.texture_matrix0);
    vertex_emissive = emissive;
    return surfacePoint(position, true).clip;
}

[shader("vertex")]
float4 fullbrightV(float3 position : POSITION, float2 texcoord0 : TEXCOORD0,
#ifdef EMISSIVE
                   float4 emissive : COLOR,
#else
                   float4 diffuse_color : COLOR, out centroid float3 vary_position : TEXCOORD1,
#endif
                   out centroid float4 vertex_color : COLOR,
                   out centroid float2 vary_texcoord0 : TEXCOORD0) : SV_Position
{
    forwardIndex();
    SurfacePosition s = surfacePoint(position, false);
    atmosphere(s.eye);
    vary_texcoord0 = animated(texcoord0);
#ifdef EMISSIVE
    vertex_color = emissive;
#else
    vertex_color = diffuse_color;
    vary_position = s.eye;
#endif
    return s.clip;
}

[shader("vertex")]
float4 fullbrightShinyV(float3 position : POSITION, float3 normal : NORMAL, float4 diffuse_color : COLOR,
                        float2 texcoord0 : TEXCOORD0, out float4 vertex_color : COLOR,
                        out float2 vary_texcoord0 : TEXCOORD0, out float3 vary_texcoord1 : TEXCOORD1,
                        out float3 vary_position : TEXCOORD2) : SV_Position
{
    forwardIndex();
    SurfacePosition s = surfacePoint(position, false);
    atmosphere(s.eye);
    vary_texcoord0 = animated(texcoord0);
    vary_texcoord1 = normalize(vectorAt(s, position, normal));
    vary_position = s.eye;
    vertex_color = diffuse_color;
    return s.clip;
}
