// SPDX-License-Identifier: GPL-3.0-or-later
#include "surfaceDraw.slang"

// Native glTF uses its own node tables. The viewer sizes the std140
// arrays to the current device limit in vec4s, not in joint counts.
struct Selection
{
    int gltf_material_id;
    int gltf_node_id;
    int materialSlots;
    int nodeSlots;
};
struct Materials { float4 gltf_material_data[1024]; };
[[vk::binding(5, 0)]] ConstantBuffer<Selection> selection;
[[vk::binding(3, 0)]] ConstantBuffer<Materials> materials;
#ifdef HAS_SKIN
struct Nodes { float4 gltf_joints[1023]; };
#else
struct Nodes { float4 gltf_nodes[1023]; };
#endif
[[vk::binding(4, 0)]] ConstantBuffer<Nodes> nodes;

float4x4 affine(float4 x, float4 y, float4 z)
{
    return float4x4(float4(x.xyz, 0), float4(y.xyz, 0), float4(z.xyz, 0), float4(x.w, y.w, z.w, 1));
}

#ifdef HAS_SKIN
float4 axis(uint4 first, float4 weights, uint lane)
{
    return nodes.gltf_joints[first.x + lane] * weights.x + nodes.gltf_joints[first.y + lane] * weights.y
         + nodes.gltf_joints[first.z + lane] * weights.z + nodes.gltf_joints[first.w + lane] * weights.w;
}

float4x4 scenePose(uint4 joints, float4 weights)
{
    uint4 start = min(joints, uint(selection.nodeSlots) / 3u - 1u) * 3u;
    return affine(axis(start, weights, 0u), axis(start, weights, 1u), axis(start, weights, 2u));
}
#else
float4x4 scenePose()
{
    int start = clamp(selection.gltf_node_id, 0, selection.nodeSlots / 3 - 1) * 3;
    return affine(nodes.gltf_nodes[start], nodes.gltf_nodes[start + 1], nodes.gltf_nodes[start + 2]);
}
#endif

struct Mapping
{
    float2 scale;
    float angle;
    float2 offset;
    int set;
};

Mapping readMap(int lane)
{
    if (selection.gltf_material_id == -1)
    {
        Mapping identity = {float2(1, 1), 0, float2(0, 0), 0};
        return identity;
    }
    int first = clamp(selection.gltf_material_id, 0, selection.materialSlots / 12 - 1) * 12 + lane;
    float4 a = materials.gltf_material_data[first], b = materials.gltf_material_data[first + 1];
    Mapping mapping = {a.xy, a.z, float2(a.w, b.x), int(b.y)};
    return mapping;
}

struct Channels
{
    float2 primary;
#ifdef MULTI_UV
    float2 secondary;
#endif
};

__target_intrinsic(glsl, "khr_texture_transform")
float2 applyKHR(float2 uv, float2 scale, float angle, float2 offset);

float2 mapUV(Channels channels, Mapping mapping)
{
    float2 uv = channels.primary;
#ifdef MULTI_UV
    if (mapping.set == 1) uv = channels.secondary;
#endif
    uv.y = 1.0 - uv.y;
    uv = applyKHR(uv, mapping.scale, mapping.angle, mapping.offset);
    uv.y = 1.0 - uv.y;
    return uv;
}

#ifdef ALPHA_BLEND
#define SAMPLE_LOCATION centroid
#else
#define SAMPLE_LOCATION
#endif

[shader("vertex")]
float4 pbrmetallicroughnessV(float3 position : POSITION, float4 diffuse_color : COLOR,
                            float2 texcoord0 : TEXCOORD0,
#ifdef HAS_SKIN
                            uint4 joint : BLENDINDICES, float4 weight4 : BLENDWEIGHT,
#endif
#ifdef MULTI_UV
                            float2 texcoord1 : TEXCOORD1,
#endif
#ifndef UNLIT
                            float3 normal : NORMAL, float4 tangent : TANGENT,
                            out SAMPLE_LOCATION float2 normal_uv : TEXCOORD0,
                            out SAMPLE_LOCATION float2 metallic_roughness_uv : TEXCOORD1,
                            out SAMPLE_LOCATION float2 occlusion_uv : TEXCOORD2,
                            out SAMPLE_LOCATION float3 vary_tangent : TEXCOORD3,
                            out nointerpolation float vary_sign : TEXCOORD4,
                            out SAMPLE_LOCATION float3 vary_normal : TEXCOORD5,
#endif
#ifdef ALPHA_BLEND
                            out centroid float3 vary_fragcoord : TEXCOORD6,
#endif
                            out SAMPLE_LOCATION float2 base_color_uv : TEXCOORD7,
                            out SAMPLE_LOCATION float2 emissive_uv : TEXCOORD8,
                            out SAMPLE_LOCATION float4 vertex_color : COLOR,
                            out SAMPLE_LOCATION float3 vary_position : TEXCOORD9) : SV_Position
{
#ifdef HAS_SKIN
    float4x4 model = scenePose(joint, weight4);
#else
    float4x4 model = scenePose();
#endif
    // Unlit draws have no tangent endpoint, so the matrix has only one
    // consumer. Do not fold it into the point multiply in that variant.
    precise float4x4 view = mul(model, draw.modelview_matrix);
    precise float4 eye = mul(float4(position, 1), view);
    precise float4 clip = mul(float4(eye.xyz, 1), draw.projection_matrix);
    vary_position = eye.xyz;
    vertex_color = diffuse_color;
    Channels channels;
    channels.primary = texcoord0;
#ifdef MULTI_UV
    channels.secondary = texcoord1;
#endif
    base_color_uv = mapUV(channels, readMap(0));
    emissive_uv = mapUV(channels, readMap(6));
#ifndef UNLIT
    Mapping bump = readMap(2);
    normal_uv = mapUV(channels, bump);
    metallic_roughness_uv = mapUV(channels, readMap(4));
    occlusion_uv = mapUV(channels, readMap(8));
    float3 n = normalize(mul(float4(normal + position, 1), view).xyz - eye.xyz);
    float3 t = mul(float4(tangent.xyz + position, 1), view).xyz - eye.xyz;
    float3 b = tangent.w * cross(n, t);
    vary_tangent = normalize(-sin(bump.angle) * b + cos(bump.angle) * t);
    vary_sign = tangent.w;
    vary_normal = n;
#endif
#ifdef ALPHA_BLEND
    vary_fragcoord = clip.xyz;
#endif
    return clip;
}
