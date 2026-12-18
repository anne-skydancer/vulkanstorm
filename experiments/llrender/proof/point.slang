// SPDX-License-Identifier: GPL-3.0-or-later
// One light, six 128x128 virtual faces. Four fine pages and one root per face.
// Every input position is relative to the light. No viewer headers or shaders.
static const uint side = 64;
static const uint quads = 12;
static const float n = 0.05;
static const float f = 16.0;

struct Command {
    uint count;
    uint instances;
    uint firstIndex;
    int baseVertex;
    uint firstInstance;
};
struct Query {
    float4 position;
    uint4 expected; // owner, light revision, caster revision, reserved
};

[[vk::binding(0,0)]] StructuredBuffer<float4> vertices;
[[vk::binding(1,0)]] RWStructuredBuffer<Command> commands;
[[vk::binding(2,0)]] StructuredBuffer<uint4> pages; // physical layer, owner, light revision, caster revision
[[vk::binding(3,0)]] Sampler2DArray<float> depths;
[[vk::binding(4,0)]] StructuredBuffer<Query> queries;
[[vk::binding(5,0)]] RWStructuredBuffer<uint4> results;

// X wins ties, then Y. The point at the light is handled by the caller.
uint faceOf(float3 v) {
    float3 a = abs(v);
    if (a.x >= max(a.y,a.z)) return v.x >= 0 ? 0 : 1;
    if (a.y >= a.z) return v.y >= 0 ? 2 : 3;
    return v.z >= 0 ? 4 : 5;
}
float3 project(uint face, float3 v) {
    switch (face) {
        case 0: return float3(-v.z, -v.y,  v.x);
        case 1: return float3( v.z, -v.y, -v.x);
        case 2: return float3( v.x,  v.z,  v.y);
        case 3: return float3( v.x, -v.z, -v.y);
        case 4: return float3( v.x, -v.y,  v.z);
        default:return float3(-v.x, -v.y, -v.z);
    }
}
float3 unproject(uint face, float2 p) {
    switch (face) {
        case 0: return float3( 1,   -p.y, -p.x);
        case 1: return float3(-1,   -p.y,  p.x);
        case 2: return float3( p.x,  1,    p.y);
        case 3: return float3( p.x, -1,   -p.y);
        case 4: return float3( p.x, -p.y,  1);
        default:return float3(-p.x, -p.y, -1);
    }
}
float depthNumerator(float d) { return n * (f - d) / (f - n); }
float4 clipPoint(float3 p, uint page) {
    uint face = page < 24 ? page / 4 : page - 24;
    float3 h = project(face, p);
    float2 tile = float2(page & 1, (page >> 1) & 1);
    float2 xy = page < 24 ? 2 * h.xy + (1 - 2 * tile) * h.z : h.xy;
    return float4(xy, depthNumerator(h.z), h.z);
}

// For this fixture use exact quad vertices as bounds. Cull only if a common
// separating plane exists. Never compact by dropping a possibly visible draw.
[shader("compute")]
[numthreads(32,1,1)]
void prepare(uint3 id : SV_DispatchThreadID) {
    if (id.x >= 30 * quads) return;
    uint page = id.x / quads;
    uint q = id.x % quads;
    uint outside = 63;
    for (uint i = 0; i < 4; ++i) {
        float4 p = clipPoint(vertices[4*q+i].xyz,page);
        outside &= (p.x < -p.w ? 1u : 0u) | (p.x > p.w ? 2u : 0u)
                 | (p.y < -p.w ? 4u : 0u) | (p.y > p.w ? 8u : 0u)
                 | (p.z < 0 ? 16u : 0u) | (p.z > p.w ? 32u : 0u);
    }
    Command c = {6, outside == 0 ? 1u : 0u, 0, int(4*q), page};
    commands[id.x] = c;
}
struct Varyings {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};
[shader("vertex")]
Varyings caster(float4 v : POSITION, uint page : TEXCOORD0) {
    Varyings o;
    o.position = clipPoint(v.xyz,page);
    float3 h = project(page < 24 ? page/4 : page-24, v.xyz);
    o.uv = h.xy / max(h.z, n);
    return o;
}
[shader("fragment")]
void cutout(Varyings i) {
    if (i.uv.x > -0.5 && i.uv.x < 0 && abs(i.uv.y) < 0.25) discard;
}

bool valid(uint4 page, uint3 expected) {
    return page.x < 30 && all(page.yzw == expected);
}

[shader("compute")]
[numthreads(32,1,1)]
void resolve(uint3 id : SV_DispatchThreadID) {
    uint count, stride;
    queries.GetDimensions(count, stride);
    if (id.x >= count) return;
    Query q = queries[id.x];
    float3 v = q.position.xyz;
    float r = length(v);
    if (r <= n || r >= f) {
        results[id.x] = uint4(6,0,0,0);
        return;
    }
    uint face = faceOf(v);
    float3 h = project(face, v);
    uint blocked = 0, parents = 0, missing = 0;
    for (int j = -1; j <= 1; ++j) {
        for (int i = -1; i <= 1; ++i) {
            // Reproject each tap. Never clamp across an atlas or cube edge.
            float3 ray = unproject(face, h.xy/h.z + float2(i,j) / float(side));
            uint other = faceOf(ray);
            float3 s = project(other, ray);
            float2 uv = saturate(0.5 * (s.xy / s.z + 1));
            uint2 texel = min(uint2(uv*(side*2)),side*2-1);
            uint4 entry = pages[4*other + texel.x/side + 2*(texel.y/side)];
            if (!valid(entry,q.expected.xyz)) {
                entry = pages[24+other];
                if (!valid(entry,q.expected.xyz)) {
                    missing++;
                    continue; // defined unshadowed fallback
                }
                parents++;
                texel >>= 1;
            }
            float d = r * s.z / length(ray);
            float z = depths.Load(int4(texel % side,entry.x,0));
            float testD = max(n, d - 0.001);
            if (depthNumerator(testD) / testD < z) blocked++;
        }
    }
    results[id.x] = uint4(face,blocked,parents,missing);
}
