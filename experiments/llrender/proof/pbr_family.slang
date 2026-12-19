// SPDX-License-Identifier: GPL-3.0-or-later
import "../shaders/pbr_response.slang";

struct Params {
    float4 mode;   // pass, pose enabled, cutoff, shadow width
    float4 factors; // roughness, metallic
    float4 emissive;
    float4 pose[3];
    float4 view[3];
    float4 projection[4];
    float4 animation[2];
    float4 transform[8];  // per texture two vec4s, matching GL packing
};
[[vk::binding(4,0)]] ConstantBuffer<Params> params;
[[vk::binding(0,0)]] Sampler2D<float4> baseMap;
[[vk::binding(1,0)]] Sampler2D<float4> normalMap;
[[vk::binding(2,0)]] Sampler2D<float4> ormMap;
[[vk::binding(3,0)]] Sampler2D<float4> glowMap;

struct Vertex {
    [[vk::location(0)]] float3 point : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float4 tangent : TANGENT;
    [[vk::location(3)]] float2 uv : TEXCOORD0;
    [[vk::location(4)]] float4 tint : COLOR;
};
struct Raster {
    float4 clip : SV_Position;
    [[vk::location(0)]] float3 normal : NORMAL;
    [[vk::location(1)]] float3 tangent : TANGENT;
    [[vk::location(2)]] nointerpolation float hand : TEXCOORD0;
    [[vk::location(3)]] float2 base : TEXCOORD1;
    [[vk::location(4)]] float2 bump : TEXCOORD2;
    [[vk::location(5)]] float2 orm : TEXCOORD3;
    [[vk::location(6)]] float2 glow : TEXCOORD4;
    [[vk::location(7)]] float4 tint : COLOR;
    [[vk::location(8)]] float2 shadow : TEXCOORD5;
};

float3 affine(float4 rows[3], float3 v, float w) {
    float4 q = float4(v,w);
    return float3(dot(rows[0],q), dot(rows[1],q), dot(rows[2],q));
}
float3 eye(float3 v, float w) {
    float3 object = params.mode.y > 0 ? affine(params.pose,v,w) : v;
    return affine(params.view, object, w);
}
float2 coordinates(float2 uv, int slot) {
    return pbrUV(uv, params.animation[0], params.animation[1],
                 params.transform[slot*2].xyz, params.transform[slot*2+1].xy);
}

[shader("vertex")]
Raster pbrVertex(Vertex v) {
    Raster r;
    float4 p = float4(eye(v.point,1),1);
    r.clip = float4(dot(params.projection[0],p),dot(params.projection[1],p),
                    dot(params.projection[2],p),dot(params.projection[3],p));
    r.normal = normalize(eye(v.normal,0));
    float4 t = pbrTangent(float4(eye(v.tangent.xyz,0),v.tangent.w),r.normal,
                           params.animation[0],params.animation[1],params.transform[2].xyz);
    r.tangent = t.xyz;
    r.hand = t.w;
    r.base = coordinates(v.uv,0);
    r.bump = coordinates(v.uv,1);
    r.orm = coordinates(v.uv,2);
    r.glow = coordinates(v.uv,3);
    r.tint = v.tint;
    r.shadow = float2(0.5 * (params.mode.w-1) * r.clip.x, r.clip.w);
    return r;
}

struct Result {
    float4 diffuse : SV_Target0;
    float4 orm : SV_Target1;
    float4 frame : SV_Target2;
    float4 emissive : SV_Target3;
};

[shader("fragment")]
Result pbrFragment(Raster r, bool front : SV_IsFrontFace) {
    uint pass = uint(params.mode.x);
    float4 texel = baseMap.Sample(r.base);
    if (pass == 4) {
        if (pbrBlendReject(texel.a*r.tint.a, r.shadow.x, r.shadow.y)) discard;
    }
    else if (pbrReject(texel.a,r.tint.a,params.mode.z,pass == 1 || pass == 2)) discard;

    float3 glow = glowMap.Sample(r.glow).rgb;
    float3 orm = ormMap.Sample(r.orm).rgb;
    float3 bump = normalMap.Sample(r.bump).rgb;
    PbrResponse m = resolvePbr(texel, r.tint, orm, bump, glow, params.emissive.xyz,
                                params.factors.x, params.factors.y, r.normal, r.tangent,
                                r.hand, front);
    Result outp;
    outp.diffuse = pass == 1 ? m.base : float4(m.base.rgb,0);
    outp.orm = float4(m.orm,0);
    outp.frame = pass == 1 ? float4(m.normal,0) : pbrFrame(m.normal);
    outp.emissive = float4(m.emissive,0);
    if (pass == 2) outp.diffuse = float4(0,0,0,pbrGlow(glow,params.emissive.xyz,r.tint.a));
    if (pass >= 3) outp.diffuse = float4(1);
    return outp;
}
