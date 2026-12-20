// SPDX-License-Identifier: GPL-3.0-or-later
// Chapter 63. Keep motion separate from material coverage and from the
// stochastic depth pass. All opacity draws have depth writes disabled.
import material_response;
#include "motion_atomic.slang"
#include "opacity_atomic_io.slang"

[[vk::binding(9,0)]] Sampler2DArray<float> opacityMap;
[[vk::binding(10,0)]] Sampler2DMS<float2> transmission;
[[vk::binding(11,0)]] Sampler2DMS<float4> motionMS;

bool finite4(float4 v)
{
    return all((asuint(v) & 0x7f800000u) != 0x7f800000u);
}

float totalAlpha(Vertex v)
{
    float4 m = v.material;
    if (!finite4(m)) discard;
    float a = blendAlpha(opacityMap.SampleLevel(v.uv,0) * m.x, m.y, m.z, m.w);
    if (!(a > 0)) discard;
    return a;
}

float4 previousDisplacement(Vertex v)
{
    if (finite4(v.previous) && v.previous.w > 0)
    {
        float3 ndc = v.previous.xyz / v.previous.w;
        if (all(ndc >= -1) && all(ndc.xy < 1) && ndc.z <= 1)
            return float4((ndc.xy * .5 + .5) * v.size - v.pixel.xy, 0, 1);
    }
    return 0;
}

float4 rectangle(Vertex v)
{
    float4 d = previousDisplacement(v);
    if (!(d.w > 0)) return float4(-65504);
    float2 q = quantize(d.xy) / 1024;
    return float4(q,-q);
}

[shader("fragment")]
[earlydepthstencil]
float4 opacityOnly(Vertex v) : SV_Target
{
    return float4(0,0,0,totalAlpha(v));
}

[shader("fragment")]
[earlydepthstencil]
float4 motionOnly(Vertex v) : SV_Target
{
    if (totalAlpha(v) <= 0) discard;
    return rectangle(v);
}

[shader("fragment")]
[earlydepthstencil]
float4 fused(Vertex v) : SV_Target
{
    float a = totalAlpha(v);
    uint2 packed = encode(previousDisplacement(v));
    mergeAxis(int3(int2(v.pixel.xy),0), packed.x);
    mergeAxis(int3(int2(v.pixel.xy),1), packed.y);
    return float4(0,0,0,a);
}

struct Both
{
    float4 colour : SV_Target0;
    float4 extent : SV_Target1;
};

[shader("fragment")]
[earlydepthstencil]
Both dual(Vertex v)
{
    Both outValue;
    outValue.colour = float4(0,0,0,totalAlpha(v));
    outValue.extent = rectangle(v);
    return outValue;
}

float4 summary(float4 pixel, float4 range)
{
    float trans = 0;
    for (int i = 0; i < 8; ++i)
        trans += transmission.Load(int2(pixel.xy), i).x;
    float2 d = .5 * (range.xy - range.zw);
    float span = length(range.xy + range.zw);
    if (any(range.xy > -range.zw)) span = -1;
    return float4(d, span, 1 - trans / 8);
}

[shader("fragment")]
float4 readOpacity(float4 pixel : SV_Position) : SV_Target
{
    return summary(pixel, 0);
}

[shader("fragment")]
float4 readSeparate(float4 pixel : SV_Position) : SV_Target
{
    return summary(pixel, readBlend(pixel));
}

[shader("fragment")]
float4 readFused(float4 pixel : SV_Position) : SV_Target
{
    return summary(pixel, readPair(pixel));
}

[shader("fragment")]
float4 readDual(float4 pixel : SV_Position) : SV_Target
{
    float4 b = float4(65504);
    for (int i = 0; i < 8; ++i)
        b = min(b, motionMS.Load(int2(pixel.xy), i));
    return summary(pixel, b);
}

// Untimed proof. Keep both the red transmission and the green glow lane.
struct Eight
{
    float4 a : SV_Target0;
    float4 b : SV_Target1;
    float4 c : SV_Target2;
    float4 d : SV_Target3;
};

[shader("fragment")]
Eight lanes(float4 pixel : SV_Position)
{
    int2 p = int2(pixel.xy);
    Eight result;
    result.a = float4(transmission.Load(p,0), transmission.Load(p,1));
    result.b = float4(transmission.Load(p,2), transmission.Load(p,3));
    result.c = float4(transmission.Load(p,4), transmission.Load(p,5));
    result.d = float4(transmission.Load(p,6), transmission.Load(p,7));
    return result;
}
