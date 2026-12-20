// SPDX-License-Identifier: GPL-3.0-or-later
// Reduction experiments for the displacement rectangle in Chapter 57.
// Layer = pixel displacement, NDC depth, opacity (negative injects failure).
[[vk::binding(0,0)]] StructuredBuffer<float4> planes;
[[vk::binding(1,0)]] [[vk::image_format("r32ui")]] RWTexture2DArray<uint> storage;
[[vk::binding(2,0)]] Sampler2DArray<uint> words;
[[vk::binding(3,0)]] Sampler2D<float4> blended;

struct Fragment
{
    float4 position : SV_Position;
    [[vk::location(0)]] nointerpolation float4 layer : COLOR0;
};

[shader("vertex")]
Fragment planeVertex(uint id : SV_VertexID)
{
    Fragment v;
    v.layer = planes[id / 3];
    v.position = float4(id % 3 == 1 ? 3 : -1, id % 3 == 2 ? 3 : -1, v.layer.z, 1);
    return v;
}

bool valid(float4 layer)
{
    return layer.w > 0 && all((asuint(layer) & 0x7f800000u) != 0x7f800000u);
}

float2 quantize(float2 d) { return round(d * 1024); }

[shader("fragment")]
[earlydepthstencil]
float4 blend(Fragment f) : SV_Target
{
    if (f.layer.w == 0) discard;
    float2 d = quantize(f.layer.xy) / 1024;
    return valid(f.layer) ? float4(d, -d) : float4(-65504);
}

// Each word starts at UINT_MAX. Zero poisons the entire pixel.
void reduce4(Fragment f)
{
    if (f.layer.w == 0) return;
    int2 p = int2(f.position.xy);
    float2 d = quantize(f.layer.xy);
    bool ok = valid(f.layer) && all(abs(d) < 16777216);
    int2 v = ok ? int2(d) : int2(0);
    uint4 q = ok ? uint4(16777216 + int4(v,-v)) : uint4(0);
    InterlockedMin(storage[int3(p,0)], q.x);
    InterlockedMin(storage[int3(p,1)], q.y);
    InterlockedMin(storage[int3(p,2)], q.z);
    InterlockedMin(storage[int3(p,3)], q.w);
}

[shader("fragment")]
[earlydepthstencil]
void minimum(Fragment f) { reduce4(f); }

[shader("fragment")]
void late(Fragment f) { reduce4(f); }

// Two MSAA controls. Only lane 7 is open at window depth 0.5. An
// outgoing coverage mask cannot retract an earlier image operation.
[shader("fragment")]
float seedDepth(uint lane : SV_SampleIndex) : SV_Depth
{
    return lane == 7 ? .75 : .25;
}

[shader("fragment")]
[earlydepthstencil]
uint maskAfterWrite(Fragment f) : SV_Coverage
{
    reduce4(f);
    return 0u;
}

uint2 encode(float4 layer)
{
    float2 q = quantize(layer.xy);
    return valid(layer) && all(abs(q) < 32767) ? uint2(q + 32768) : uint2(0);
}

// Pair the lower and negated upper bound in one atomic word per axis.
// No spinning if a warp continually loses arbitration.
void mergeAxis(int3 p, uint v)
{
    uint proposal = v == 0 ? 0 : v | ((65536u - v) << 16);
    uint expected = 0xffffffffu;
    for (int i = 0; i < 16; ++i)
    {
        uint old;
        InterlockedCompareExchange(storage[p], expected, proposal, old);
        if (old == expected) return;
        expected = old;
        proposal = min(proposal & 65535u, old & 65535u) | (min(proposal >> 16, old >> 16) << 16);
        if (proposal == old) return;
    }
    InterlockedMin(storage[p], 0u);
}

[shader("fragment")]
[earlydepthstencil]
void pairBounds(Fragment f)
{
    if (f.layer.w == 0) return;
    uint2 v = encode(f.layer);
    mergeAxis(int3(int2(f.position.xy),0), v.x);
    mergeAxis(int3(int2(f.position.xy),1), v.y);
}

[shader("fragment")]
[earlydepthstencil]
void agree(Fragment f)
{
    if (f.layer.w == 0) return;
    uint2 v = encode(f.layer);
    uint code = v.x | (v.y << 16);
    int3 p = int3(int2(f.position.xy),0);
    uint old;
    InterlockedCompareExchange(storage[p], 0xffffffffu, code, old);
    if (old != 0xffffffffu && old != code && old != 0)
        InterlockedMin(storage[p], 0u);
}

float4 decode(uint4 q, int offset)
{
    if (any(q == 0u) || any(q == 0xffffffffu)) return float4(-65504);
    return float4(int4(q) - offset) / 1024;
}

[shader("fragment")]
float4 readMinimum(float4 pixel : SV_Position) : SV_Target
{
    int2 p = int2(pixel.xy);
    uint4 q = uint4(words.Load(int4(p,0,0)), words.Load(int4(p,1,0)),
                    words.Load(int4(p,2,0)), words.Load(int4(p,3,0)));
    if (all(q == 0xffffffffu)) return float4(65504);
    return decode(q,16777216);
}

[shader("fragment")]
float4 readPair(float4 pixel : SV_Position) : SV_Target
{
    int2 p = int2(pixel.xy);
    uint2 q = uint2(words.Load(int4(p,0,0)), words.Load(int4(p,1,0)));
    if (all(q == 0xffffffffu)) return float4(65504);
    return decode(uint4(q & 65535u, q >> 16),32768);
}

[shader("fragment")]
float4 readAgree(float4 pixel : SV_Position) : SV_Target
{
    uint q = words.Load(int4(int2(pixel.xy),0,0));
    if (q == 0xffffffffu) return float4(65504);
    if (q == 0u) return float4(-65504);
    int2 d = int2(uint2(q & 65535u, q >> 16)) - 32768;
    return float4(d,-d) / 1024;
}

[shader("fragment")]
float4 readBlend(float4 pixel : SV_Position) : SV_Target
{
    return blended.Load(int3(int2(pixel.xy),0));
}
