// SPDX-License-Identifier: GPL-3.0-or-later
import material_response;

struct Draw {
    float4 flags; // program index, cutoff, environment, brightness
    float4 reflectance;
    float4 pose[3]; // resolved affine pose for this invocation
    float4 view[3];
    float4 projection[4];
    float4 normalRows[3];
    float4 uv[2];
    float4 lighting; // x is the injected forward glare term
};
[[vk::binding(3,0)]] ConstantBuffer<Draw> draw;
[[vk::binding(0,0)]] Sampler2D<float4> baseMap;
[[vk::binding(1,0)]] Sampler2D<float4> normalMap;
[[vk::binding(2,0)]] Sampler2D<float4> specularMap;

struct Vertex {
    [[vk::location(0)]] float3 point : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float4 tangent : TANGENT;
    [[vk::location(3)]] float2 base : TEXCOORD0;
    [[vk::location(4)]] float2 bump : TEXCOORD1;
    [[vk::location(5)]] float2 gloss : TEXCOORD2;
    [[vk::location(6)]] float4 tint : COLOR;
};
struct Raster {
    float4 clip : SV_Position;
    [[vk::location(0)]] float3 eye : TEXCOORD0;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float3 tangent : TANGENT;
    [[vk::location(3)]] nointerpolation float hand : TEXCOORD1;
    [[vk::location(4)]] float2 base : TEXCOORD2;
    [[vk::location(5)]] float2 bump : TEXCOORD3;
    [[vk::location(6)]] float2 gloss : TEXCOORD4;
    [[vk::location(7)]] float4 tint : COLOR;
};

float3 apply(float4 rows[3], float3 v, float w) {
    float4 q = float4(v,w);
    return float3(dot(rows[0],q), dot(rows[1],q), dot(rows[2],q));
}
float3 direction(float3 v, bool rigged) {
    return normalize(rigged ? apply(draw.view,apply(draw.pose,v,0),0) : apply(draw.normalRows,v,0));
}
float2 coordinates(float2 uv) {
    float4 v = float4(uv,0,1);
    return float2(dot(draw.uv[0],v), dot(draw.uv[1],v));
}

[shader("vertex")]
Raster materialVertex(Vertex v) {
    Raster r;
    bool rigged = (uint(draw.flags.x) & 16) != 0;
    float3 object = rigged ? apply(draw.pose,v.point,1) : v.point;
    r.eye = apply(draw.view,object,1);
    float4 eye = float4(r.eye,1);
    r.clip = float4(dot(draw.projection[0],eye), dot(draw.projection[1],eye),
                    dot(draw.projection[2],eye), dot(draw.projection[3],eye));
    r.normal = direction(v.normal,rigged);
    r.tangent = (uint(draw.flags.x) & 8) != 0 ? direction(v.tangent.xyz,rigged) : float3(0);
    r.hand = v.tangent.w;
    r.base = coordinates(v.base);
    r.bump = coordinates(v.bump);
    r.gloss = coordinates(v.gloss);
    r.tint = v.tint;
    return r;
}

struct Result {
    float4 diffuse : SV_Target0;
    float4 specular : SV_Target1;
    float4 frame : SV_Target2;
    float4 diagnostic : SV_Target3;
};

// The blend outputs describe inputs to lighting and its resulting alpha.
// They are never published as a deferred G-buffer.
[shader("fragment")]
Result materialFragment(Raster r) {
    uint key = uint(draw.flags.x);
    uint mode = key & 3;
    float4 texel = baseMap.Sample(r.base);
    float4 bump = (key & 8) != 0 ? normalMap.Sample(r.bump) : float4(.5,.5,1,1);
    float4 gloss = (key & 4) != 0 ? specularMap.Sample(r.gloss) : float4(1);
    if (mode == 2 && texel.a < draw.flags.y - 1.0/512.0) discard;
    MaterialResponse m = resolveSurface(mode,texel,r.tint,draw.reflectance,gloss,bump,
        r.normal,r.tangent,r.hand,draw.flags.z,draw.flags.w,draw.lighting.x);
    Result result = {m.diffuse,m.specular,m.frame,float4(r.eye,r.clip.z)};
    return result;
}
