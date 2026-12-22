// SPDX-License-Identifier: GPL-3.0-or-later
#include "surfaceDraw.slang"

// The simple family shares the packed G-buffer inputs. Omit unused colour
// and position channels only on the dedicated diffuseNoColor program.
[shader("vertex")]
float4 diffuseV(float3 position : POSITION, float3 normal : NORMAL, float2 texcoord0 : TEXCOORD0,
#ifndef TREE
                float4 diffuse_color : COLOR,
#endif
                out float3 vary_normal : TEXCOORD0, out float4 vertex_color : COLOR,
                out float2 vary_texcoord0 : TEXCOORD1, out float3 vary_position : TEXCOORD2) : SV_Position
{
    SurfacePosition s = surfacePoint(position, false);
    vary_normal = normalize(vectorAt(s, position, normal));
    vary_position = s.eye;
    vary_texcoord0 = animated(texcoord0);
#ifdef TREE
    vertex_color = 1;
#else
    vertex_color = diffuse_color;
#ifndef EYES
    forwardIndex();
#endif
#endif
    return s.clip;
}

[shader("vertex")]
float4 diffuseNoColorV(float3 position : POSITION, float3 normal : NORMAL, float2 texcoord0 : TEXCOORD0,
                       out float3 vary_normal : TEXCOORD0, out float2 vary_texcoord0 : TEXCOORD1) : SV_Position
{
    vary_normal = normalize(mul(normal, draw.normal_matrix));
    vary_texcoord0 = animated(texcoord0);
    return projectStatic(position);
}

[shader("vertex")]
float4 bumpV(float3 position : POSITION, float3 normal : NORMAL, float4 tangent : TANGENT,
             float4 diffuse_color : COLOR, float2 texcoord0 : TEXCOORD0,
             out float3 vary_mat0 : TEXCOORD0, out float3 vary_mat1 : TEXCOORD1,
             out float3 vary_mat2 : TEXCOORD2, out float4 vertex_color : COLOR,
             out float2 vary_texcoord0 : TEXCOORD3, out float3 vary_position : TEXCOORD4) : SV_Position
{
    SurfacePosition s = surfacePoint(position, true);
    float3 n = normalize(vectorAt(s, position, normal));
    float3 t = normalize(vectorAt(s, position, tangent.xyz));
    float3 b = cross(n, t) * tangent.w;
    vary_mat0 = float3(t.x, b.x, n.x);
    vary_mat1 = float3(t.y, b.y, n.y);
    vary_mat2 = float3(t.z, b.z, n.z);
    vary_texcoord0 = animated(texcoord0);
    vertex_color = diffuse_color;
    vary_position = s.eye;
    return s.clip;
}

[shader("vertex")]
float4 materialV(float3 position : POSITION, float3 normal : NORMAL,
                 float4 diffuse_color : COLOR, float2 texcoord0 : TEXCOORD0,
#ifdef HAS_NORMAL_MAP
                 float4 tangent : TANGENT, float2 texcoord1 : TEXCOORD1,
                 out centroid float3 vary_tangent : TEXCOORD1,
                 out nointerpolation float vary_sign : TEXCOORD2,
                 out centroid float2 vary_texcoord1 : TEXCOORD3,
#endif
#ifdef HAS_SPECULAR_MAP
                 float2 texcoord2 : TEXCOORD2, out centroid float2 vary_texcoord2 : TEXCOORD4,
#endif
                 out centroid float3 vary_position : TEXCOORD0, out centroid float3 vary_normal : TEXCOORD5,
                 out centroid float4 vertex_color : COLOR, out centroid float2 vary_texcoord0 : TEXCOORD6) : SV_Position
{
    SurfacePosition s = surfacePoint(position, true);
    vary_position = s.eye;
    vary_normal = normalize(vectorAt(s, position, normal));
    vertex_color = diffuse_color;
    vary_texcoord0 = animated(texcoord0);
#ifdef HAS_NORMAL_MAP
    vary_tangent = normalize(vectorAt(s, position, tangent.xyz));
    vary_sign = tangent.w;
    vary_texcoord1 = animated(texcoord1);
#endif
#ifdef HAS_SPECULAR_MAP
    vary_texcoord2 = animated(texcoord2);
#endif
    return s.clip;
}

[shader("vertex")]
float4 impostorV(float3 position : POSITION, float2 texcoord0 : TEXCOORD0,
                 out float2 vary_texcoord0 : TEXCOORD0) : SV_Position
{
    vary_texcoord0 = animated(texcoord0);
    return projectStatic(position);
}

[shader("vertex")]
float4 terrainV(float3 position : POSITION, float3 normal : NORMAL, float2 texcoord1 : TEXCOORD1,
                out float3 pos : TEXCOORD0, out float3 vary_normal : TEXCOORD1,
                out float4 vary_texcoord0 : TEXCOORD2, out float4 vary_texcoord1 : TEXCOORD3) : SV_Position
{
    float4 vertex = float4(position, 1);
    pos = mul(vertex, draw.modelview_matrix).xyz;
    vary_normal = normalize(mul(normal, draw.normal_matrix));
    float2 uv = float2(dot(vertex, draw.object_plane_s), dot(vertex, draw.object_plane_t));
    vary_texcoord0 = float4(animated(uv), texcoord1);
    vary_texcoord1 = float4(texcoord1 - float2(2, 0), texcoord1 - float2(1, 0));
    return projectStatic(position);
}
