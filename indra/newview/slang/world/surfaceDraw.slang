// SPDX-License-Identifier: GPL-3.0-or-later
// The display program links these services separately. Slang owns the
// vertex equations. Only this interface knows the GL link names.
__target_intrinsic(glsl, "getObjectSkinnedTransform")
float4x4 objectSkin();
__target_intrinsic(glsl, "getSkinnedTransform")
float4x4 avatarSkin();
__target_intrinsic(glsl, "passTextureIndex")
void forwardIndex();
__target_intrinsic(glsl, "calcAtmospherics")
void atmosphere(float3 eye);
__target_intrinsic(glsl, "calcLighting")
float4 lighting(float3 eye, float3 direction, float4 tint);
__target_intrinsic(glsl, "texture_transform")
float2 textureUV(float2 uv, float4 mapping[2], float4x4 animation);
__target_intrinsic(glsl, "tangent_space_transform")
float4 textureBasis(float4 tangent, float3 normal, float4 mapping[2], float4x4 animation);

struct Draw
{
    float4x4 modelview_matrix;
    float4x4 projection_matrix;
    float4x4 modelview_projection_matrix;
    float4x4 texture_matrix0;
    float3x3 normal_matrix;
    float4 color;
    float near_clip;
    float shadow_target_width;
    float3 box_center;
    float3 box_size;
    float4 texture_base_color_transform[2];
    float4 texture_normal_transform[2];
    float4 texture_metallic_roughness_transform[2];
    float4 texture_emissive_transform[2];
    float4 object_plane_s;
    float4 object_plane_t;
};
[[vk::binding(6, 0)]] ConstantBuffer<Draw> draw;

float4x4 surfaceView()
{
#ifdef HAS_SKIN
    return mul(objectSkin(), draw.modelview_matrix);
#else
    return draw.modelview_matrix;
#endif
}

float2 animated(float2 uv)
{
    return mul(float4(uv, 0, 1), draw.texture_matrix0).xy;
}

// Keep this operation separate from the ordinary multiply for lighting.
// Sharing the strict result changes the mirror plane at high altitude.
float4 projectStatic(float3 point)
{
    precise float4 eye = mul(float4(point, 1), draw.modelview_matrix);
    precise float4 clip = mul(eye, draw.projection_matrix);
    return clip;
}

struct SurfacePosition
{
    float4 clip;
    float3 eye;
    float4x4 view;
};

SurfacePosition surfacePoint(float3 point, bool pointW)
{
    SurfacePosition s;
    s.view = surfaceView();
#ifdef HAS_SKIN
    precise float4 eye = mul(float4(point, 1), s.view);
    precise float4 projected = mul(pointW ? float4(eye.xyz, 1) : eye, draw.projection_matrix);
    s.clip = projected;
    s.eye = eye.xyz;
#else
    s.clip = projectStatic(point);
    s.eye = mul(float4(point, 1), s.view).xyz;
#endif
    return s;
}

float3 vectorAt(SurfacePosition s, float3 point, float3 vector)
{
#ifdef HAS_SKIN
    return mul(float4(vector + point, 1), s.view).xyz - s.eye;
#else
    return mul(vector, draw.normal_matrix);
#endif
}

float4 avatarEye(float4x4 skin, float4 point)
{
    return float4(dot(skin[0], point), dot(skin[1], point), dot(skin[2], point), 1);
}

float3 avatarDirection(float4x4 skin, float3 n)
{
    return normalize(float3(dot(skin[0].xyz, n), dot(skin[1].xyz, n), dot(skin[2].xyz, n)));
}
