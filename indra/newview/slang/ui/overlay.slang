// SPDX-License-Identifier: GPL-3.0-or-later
// Overlay draws only use the uniform palette. Share the display joint math.
#include "../world/skinHelpers.slang"

struct Overlay
{
    float4x4 projection_matrix;
    float4x4 modelview_matrix;
    float4x4 texture_matrix0;
    float4x4 modelview_projection_matrix;
    float4 color;
    float3 box_center;
    float debug_normal_draw_length;
    float3 box_size;
};
[[vk::binding(6, 0)]] ConstantBuffer<Overlay> overlay;
[[vk::binding(0, 0)]] Sampler2D<float4> diffuseMap;

float4x4 eyeTransform(float4 weights)
{
#ifdef HAS_SKIN
    return mul(objectPose(weights), overlay.modelview_matrix);
#else
    return overlay.modelview_matrix;
#endif
}

float4 project(float3 p, float4x4 view)
{
    precise float4 eye = mul(float4(p, 1), view);
    precise float4 clip = mul(eye, overlay.projection_matrix);
    return clip;
}

[shader("vertex")]
float4 highlightV(float3 position : POSITION, float2 texcoord0 : TEXCOORD0,
#ifdef HAS_SKIN
                  float4 weight4 : BLENDWEIGHT,
#endif
                  out float2 vary_texcoord0 : TEXCOORD0) : SV_Position
{
    vary_texcoord0 = mul(float4(texcoord0, 0, 1), overlay.texture_matrix0).xy;
#ifdef HAS_SKIN
    return project(position, eyeTransform(weight4));
#else
    return project(position, overlay.modelview_matrix);
#endif
}

[shader("fragment")]
float4 highlightF(float2 vary_texcoord0 : TEXCOORD0) : SV_Target
{
    return max(overlay.color * diffuseMap.Sample(vary_texcoord0), 0);
}

struct Deferred
{
    float4 diffuse : SV_Target0;
    float4 specular : SV_Target1;
    float4 normal : SV_Target2;
#ifdef HAS_EMISSIVE
    float4 emissive : SV_Target3;
#endif
};

[shader("fragment")]
Deferred deferredHighlightF(float2 vary_texcoord0 : TEXCOORD0)
{
    Deferred d = {};
    d.diffuse = overlay.color * diffuseMap.Sample(vary_texcoord0);
    d.normal = float4(0, 1, 0, 0); // skip atmosphere
    return d;
}

[shader("vertex")]
float4 occlusionV(float3 position : POSITION) : SV_Position
{
    return project(position, overlay.modelview_matrix);
}

[shader("vertex")]
float4 occlusionSkinnedV(float3 position : POSITION, float4 weight4 : BLENDWEIGHT) : SV_Position
{
    float4x4 view = mul(objectPose(weight4), overlay.modelview_matrix);
    // Keep the eye-space rounding before restoring homogeneous w.
    precise float4 eye = mul(float4(position, 1), view);
    precise float4 clip = mul(float4(eye.xyz, 1), overlay.projection_matrix);
    return clip;
}

[shader("vertex")]
float4 occlusionCubeV(float3 position : POSITION) : SV_Position
{
    float3 point = position * overlay.box_size + overlay.box_center;
    return mul(float4(point, 1), overlay.modelview_projection_matrix);
}

[shader("fragment")]
Deferred occlusionF()
{
    Deferred d = {};
    d.normal = float4(1, 0, 0, 0.67); // PBR flag
#ifdef HAS_EMISSIVE
    d.emissive = float4(1, 0, 0, 0);
#endif
    return d;
}

[shader("vertex")]
float4 debugV(float3 position : POSITION
#ifdef HAS_SKIN
              , float4 weight4 : BLENDWEIGHT
#endif
              ) : SV_Position
{
#ifdef HAS_SKIN
    float4 eye = mul(float4(position, 1), eyeTransform(weight4));
    return mul(eye, overlay.projection_matrix);
#else
    return mul(float4(position, 1), overlay.modelview_projection_matrix);
#endif
}

[shader("fragment")]
float4 debugF() : SV_Target
{
    return max(overlay.color, 0);
}

struct DebugPoint
{
    float4 clip : SV_Position;
    float4 normal_g : TEXCOORD0;
#ifdef HAS_ATTRIBUTE_TANGENT
    float4 tangent_g : TEXCOORD1;
#endif
};

float4 endpoint(float3 p, float3 axis, float4 eye, float4x4 view)
{
    float4 other = mul(float4(p + axis, 1), view);
    other.xyz = overlay.debug_normal_draw_length * normalize(other.xyz - eye.xyz) + eye.xyz;
    return mul(other, overlay.projection_matrix);
}

[shader("vertex")]
DebugPoint normaldebugV(float3 position : POSITION, float3 normal : NORMAL
#ifdef HAS_ATTRIBUTE_TANGENT
                        , float4 tangent : TANGENT
#endif
#ifdef HAS_SKIN
                        , float4 weight4 : BLENDWEIGHT
#endif
                        )
{
#ifdef HAS_SKIN
    float4x4 view = eyeTransform(weight4);
#else
    float4x4 view = overlay.modelview_matrix;
#endif
    float4 eye = mul(float4(position, 1), view);
    DebugPoint p;
    p.clip = mul(eye, overlay.projection_matrix);
    p.normal_g = endpoint(position, normal, eye, view);
#ifdef HAS_ATTRIBUTE_TANGENT
    p.tangent_g = endpoint(position, tangent.xyz, eye, view);
#endif
    return p;
}

struct LinePoint
{
    float4 clip : SV_Position;
    float4 vertex_color : COLOR;
};

[shader("geometry")]
#ifdef HAS_ATTRIBUTE_TANGENT
[maxvertexcount(12)]
#else
[maxvertexcount(6)]
#endif
void normaldebugG(triangle DebugPoint points[3], inout LineStream<LinePoint> lines)
{
    for (int i = 0; i < 3; ++i)
    {
        LinePoint p;
        p.vertex_color = float4(1, 1, 0, 1);
        p.clip = points[i].clip;
        lines.Append(p);
        p.clip = points[i].normal_g;
        lines.Append(p);
        lines.RestartStrip();
#ifdef HAS_ATTRIBUTE_TANGENT
        p.vertex_color = float4(0, 1, 1, 1);
        p.clip = points[i].clip;
        lines.Append(p);
        p.clip = points[i].tangent_g;
        lines.Append(p);
        lines.RestartStrip();
#endif
    }
}

[shader("fragment")]
float4 normaldebugF(float4 vertex_color : COLOR) : SV_Target
{
    return max(vertex_color, 0);
}
