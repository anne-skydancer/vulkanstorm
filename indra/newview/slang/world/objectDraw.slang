// SPDX-License-Identifier: GPL-3.0-or-later
#include "surfaceDraw.slang"

[shader("vertex")]
float4 objectBumpV(float3 position : POSITION, float2 texcoord0 : TEXCOORD0, float2 texcoord1 : TEXCOORD1,
                   out float2 vary_texcoord0 : TEXCOORD0, out float2 vary_texcoord1 : TEXCOORD1,
                   out float3 vary_position : TEXCOORD2) : SV_Position
{
    float4 eye = mul(float4(position, 1), surfaceView());
    vary_position = eye.xyz;
    vary_texcoord0 = animated(texcoord0);
    vary_texcoord1 = animated(texcoord1);
#ifdef HAS_SKIN
    return mul(eye, draw.projection_matrix);
#else
    return mul(float4(position, 1), draw.modelview_projection_matrix);
#endif
}

[shader("vertex")]
float4 simpleNoAtmosV(float3 position : POSITION, out float4 vertex_color : COLOR,
                      out float4 vertex_position : TEXCOORD0) : SV_Position
{
    vertex_color = draw.color;
    vertex_position = mul(float4(position, 1), draw.modelview_projection_matrix);
    return vertex_position;
}

[shader("vertex")]
float4 simpleNoColorV(float3 position : POSITION, float3 normal : NORMAL, float2 texcoord0 : TEXCOORD0,
                      out float4 vertex_color : COLOR, out float2 vary_texcoord0 : TEXCOORD0) : SV_Position
{
    float3 eye = mul(float4(position, 1), draw.modelview_matrix).xyz;
    float3 n = normalize(mul(normal, draw.normal_matrix));
    atmosphere(eye);
    vertex_color = lighting(eye, n, draw.color);
    vary_texcoord0 = animated(texcoord0);
    return mul(float4(position, 1), draw.modelview_projection_matrix);
}

[shader("vertex")]
float4 previewPhysicsV(float3 position : POSITION, float2 texcoord0 : TEXCOORD0,
                       out float2 vary_texcoord0 : TEXCOORD0) : SV_Position
{
    vary_texcoord0 = animated(texcoord0);
    return mul(float4(position, 1), draw.modelview_projection_matrix);
}

struct PreviewLights
{
    float4 ambient_color;
    float4 light_position[8];
    float3 light_diffuse[8];
};
[[vk::binding(5, 0)]] ConstantBuffer<PreviewLights> lights;

[shader("vertex")]
float4 previewV(float3 position : POSITION, float3 normal : NORMAL, float2 texcoord0 : TEXCOORD0,
                out float4 vertex_color : COLOR, out float2 vary_texcoord0 : TEXCOORD0) : SV_Position
{
    float4 point = float4(position, 1);
#ifdef HAS_SKIN
    float4x4 view = surfaceView();
    float4 eye = mul(point, view);
    float3 n = normalize(mul(float4(normal + position, 1), view).xyz - eye.xyz);
    float4 clip = mul(eye, draw.projection_matrix);
#else
    float3 n = normalize(mul(normal, draw.normal_matrix));
    float4 clip = mul(point, draw.modelview_projection_matrix);
#endif
    float4 result = lights.ambient_color;
    [ForceUnroll]
    for (int i = 1; i < 4; ++i)
        result.rgb += lights.light_diffuse[i] * max(dot(n, lights.light_position[i].xyz), 0);
    vary_texcoord0 = animated(texcoord0);
    vertex_color = result * draw.color;
    return clip;
}
