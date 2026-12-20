// SPDX-License-Identifier: GPL-3.0-or-later
// Both entry points consume the same pages and placement/look records.
// Fields and offsets are checked against core/mesh_records.h.
import skin;
#include "attributes.slang"

struct Placement
{
    float4 model[4], direction[3], previous[4], scale;
    uint4 refs;
};
struct Look
{
    float4 animation[4], cosineMask, sineBump, transform[3];
    uint4 packed, extra;
};
struct View
{
    float4 view[4], projection[4], combined[4], light[4], lightProjection[4], lightCombined[4];
    float4 direction[3];
};
struct Mesh { uint4 range; };
struct Shading { float4 normal, tangent, uv; };
struct Original { float4 position, normal; };

[[vk::binding(0,0)]] StructuredBuffer<View> views;
[[vk::binding(1,0)]] StructuredBuffer<Placement> placements;
[[vk::binding(2,0)]] StructuredBuffer<Look> looks;
[[vk::binding(3,0)]] StructuredBuffer<Mesh> meshes;
[[vk::binding(4,0)]] StructuredBuffer<float4> positions;
[[vk::binding(5,0)]] StructuredBuffer<Shading> shading;
// Slot 6 is the shared skin palette.
[[vk::binding(7,0)]] StructuredBuffer<float4> weights;
[[vk::binding(8,0)]] StructuredBuffer<float2> privateUV;
[[vk::binding(9,0)]] StructuredBuffer<Original> origins;

struct Order
{
    [[vk::location(0)]] float4 tint : COLOR0;
    [[vk::location(1)]] float4 glow : COLOR1;
    [[vk::location(3)]] uint placement : TEXCOORD4;
};
struct Vertex
{
    [[vk::location(0)]] float4 position : POSITION;
    [[vk::location(1)]] float4 normal : NORMAL;
    [[vk::location(2)]] float4 tangent : TANGENT;
    [[vk::location(3)]] float4 weights : BLENDWEIGHT;
    [[vk::location(4)]] float4 uv : TEXCOORD0;
};

float4x4 columns(float4 c[4]) { return float4x4(c[0], c[1], c[2], c[3]); }

float3 affine(float4 m[4], float3 v)
{
    precise float3 world = (v.x*m[0].xyz + v.y*m[1].xyz) + (v.z*m[2].xyz + m[3].xyz);
    return world;
}
float3 rotate3(float4 m[3], float3 v)
{
    precise float3 rotated = (v.x*m[0].xyz + v.y*m[1].xyz) + v.z*m[2].xyz;
    return rotated;
}
float2 transformUV(Look look, float2 uv, uint c)
{
    if ((uint(look.cosineMask.w) & (1u << c)) == 0) return uv;
    float4 st = look.transform[c];
    float co = look.cosineMask[c], si = look.sineBump[c];
    precise float2 p = uv - 0.5;
    precise float2 r = p.x * float2(co, -si) + p.y * float2(si, co);
    precise float2 result = r * st.xy + (st.zw + 0.5);
    return result;
}

Result project(Vertex v, Order order, uint local, Placement place, uint address)
{
    Look look = looks[place.refs.y];
    View camera = views[place.refs.z];
    uint flags = look.packed.z;
    bool rigged = (flags & 1) != 0;
    Result o;
    precise float4 world = float4(rigged ? v.position.xyz : affine(place.model, v.position.xyz), 1);
    o.world = world;
    o.normal = float4(rigged ? v.normal.xyz : rotate3(place.direction, v.normal.xyz), 0);
    o.tangent = rigged ? v.tangent : float4(rotate3(place.direction, v.tangent.xyz), v.tangent.w);
    o.weights = rigged ? v.weights : float4(0);
    o.tint = order.tint;
    o.glow = order.glow;
    float2 uv = v.uv.xy;
    if ((flags & 2) != 0)
    {
        float3 p = v.position.xyz, n = v.normal.xyz;
        if (rigged)
        {
            Original original = origins[address];
            p = original.position.xyz;
            n = original.normal.xyz;
        }
        uv = planar(p * place.scale.xyz, n);
    }
    bool animate = (flags & 4) != 0;
    float2 base;
    if (animate)
    {
        precise float2 a = (uv.x * look.animation[0].xy + uv.y * look.animation[1].xy) + look.animation[3].xy;
        base = a;
    }
    else base = transformUV(look, uv, 0);
    o.uv01 = float4(base, 0, 0);
    o.uv2 = 0;
    if ((flags & 8) != 0)
    {
        o.uv01.zw = animate ? base : transformUV(look, uv, 1);
        o.uv2.xy = animate ? base : transformUV(look, uv, 2);
    }
    else if (look.sineBump.w != 0)
        o.uv01.zw = privateUV[look.extra.x + local];

    float4x4 view = columns(camera.view), projection = columns(camera.projection);
    if (rigged)
    {
        float3 eye, n;
        skinVertex(world.xyz, o.normal.xyz, o.tangent, v.weights, view, projection,
                   eye, n, o.viewTangent, o.clip);
        o.eye = float4(eye, 1);
        o.viewNormal = float4(n, 0);
        o.shadow = skinShadow(world.xyz, v.weights, columns(camera.light), columns(camera.lightProjection));
        o.combined = o.clip;
    }
    else
    {
        precise float4 eye = mul(world, view);
        precise float4 clip = mul(eye, projection);
        precise float4 shadow = mul(world, columns(camera.lightCombined));
        precise float4 combined = mul(world, columns(camera.combined));
        o.eye = eye;
        o.clip = clip;
        o.shadow = shadow;
        o.combined = combined;
        float3x3 nm = float3x3(camera.direction[0].xyz, camera.direction[1].xyz, camera.direction[2].xyz);
        precise float3 vn = mul(o.normal.xyz, nm);
        precise float3 vt = mul(o.tangent.xyz, nm);
        o.viewNormal = float4(vn, 0);
        o.viewTangent = float4(vt, o.tangent.w);
    }
    return o;
}

[shader("vertex")]
Result instance([[vk::location(0)]] Vertex v, [[vk::location(7)]] Order order, uint local : SV_VertexID)
{
    Placement place = placements[order.placement];
    return project(v, order, local, place, meshes[place.refs.x].range.x + local);
}

[shader("vertex")]
Result pull([[vk::location(7)]] Order order, uint local : SV_VertexID)
{
    Placement place = placements[order.placement];
    uint address = meshes[place.refs.x].range.x + local;
    Shading s = shading[address];
    Vertex v;
    v.position = positions[address];
    v.normal = s.normal;
    v.tangent = s.tangent;
    v.uv = s.uv;
    v.weights = (looks[place.refs.y].packed.z & 1) != 0 ? weights[address] : float4(0);
    return project(v, order, local, place, address);
}
