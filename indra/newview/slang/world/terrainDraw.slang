// SPDX-License-Identifier: GPL-3.0-or-later
#include "surfaceDraw.slang"

__target_intrinsic(glsl, "terrain_texture_transform")
float2 planeUV(float2 uv, float4 mapping[2]);
__target_intrinsic(glsl, "terrain_tangent_space_transform")
float4 planeBasis(float4 tangent, float3 normal, float4 mapping[2]);

struct Terrain
{
    float4 terrain_texture_transforms[5];
    float region_scale;
};
[[vk::binding(5, 0)]] ConstantBuffer<Terrain> terrain;

// Each material occupies five consecutive scalars. Keep the four materials
// packed into five vec4 uniforms and pack UV pairs horizontally for the
// existing one-plane and five-direction triplanar fragment layouts.
float scalar(int at)
{
    return terrain.terrain_texture_transforms[at / 4][at % 4];
}

[shader("vertex")]
float4 pbrterrainV(float3 position : POSITION, float3 normal : NORMAL,
                   out float3 vary_position : TEXCOORD0, out float3 vary_normal : TEXCOORD1,
#ifdef PAINT_MAP
                   out float2 vary_texcoord : TEXCOORD2,
#else
                   float2 texcoord1 : TEXCOORD1,
                   out float4 vary_texcoord0 : TEXCOORD2, out float4 vary_texcoord1 : TEXCOORD3,
#endif
#ifdef NORMAL_DETAIL
                   float4 tangent : TANGENT, out float3 vary_tangents[4] : TEXCOORD4,
                   out nointerpolation float vary_signs[4] : TEXCOORD8,
#endif
#ifdef THREE_PLANES
                   out float3 vary_vertex_normal : TEXCOORD12, out float4 vary_coords[10] : TEXCOORD13
#else
                   out float4 vary_coords[2] : TEXCOORD13
#endif
                   ) : SV_Position
{
    float3 n = mul(normal, draw.normal_matrix);
    vary_normal = normalize(n);
    vary_position = mul(float4(position, 1), draw.modelview_matrix).xyz;
#ifdef NORMAL_DETAIL
    float3 t = mul(tangent.xyz, draw.normal_matrix);
#endif
#ifdef THREE_PLANES
    vary_vertex_normal = normal;
    float2 coords[20];
#else
    float2 coords[4];
#endif
    [ForceUnroll]
    for (int layer = 0; layer < 4; ++layer)
    {
        int i = layer * 5;
        float4 mapping[2] = { float4(scalar(i), scalar(i + 1), scalar(i + 2), 0),
                              float4(scalar(i + 3), scalar(i + 4), 0, 0) };
#ifdef NORMAL_DETAIL
        float4 basis = planeBasis(float4(t, tangent.w), n, mapping);
        vary_tangents[layer] = normalize(basis.xyz);
        vary_signs[layer] = basis.w;
#endif
#ifdef THREE_PLANES
        coords[i] = planeUV(position.xy, mapping);
        coords[i + 1] = planeUV(position.yz, mapping);
        coords[i + 2] = planeUV(float2(-position.x, position.z), mapping);
        coords[i + 3] = planeUV(float2(-position.y, position.z), mapping);
        coords[i + 4] = planeUV(position.xz, mapping);
#else
        coords[layer] = planeUV(position.xy, mapping);
#endif
    }
    [ForceUnroll]
    for (int pair = 0; pair < coords.getCount() / 2; ++pair)
        vary_coords[pair] = float4(coords[pair * 2], coords[pair * 2 + 1]);
#ifdef PAINT_MAP
    vary_texcoord = position.xy / terrain.region_scale;
#else
    vary_texcoord0 = float4(0, 0, texcoord1);
    vary_texcoord1 = float4(texcoord1 - float2(2, 0), texcoord1 - float2(1, 0));
#endif
    return projectStatic(position);
}
