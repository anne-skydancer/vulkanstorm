// SPDX-License-Identifier: GPL-3.0-or-later
// Chapter 57 experiment. Four stable surface slots document which previous
// texels a filter may read. This deliberately pays for a full reference.
struct Rows
{
    float4 x, y, z, w;
};

struct Pose
{
    Rows a, b, model, view, projection;
};

struct Draw
{
    float4 dimensions;  // viewport, depth in NDC, stable slot
    Pose current, previous;
};

[[vk::binding(0,0)]] ConstantBuffer<Draw> drawable;

float4 apply(Rows m, float4 p)
{
    return float4(dot(m.x, p), dot(m.y, p), dot(m.z, p), dot(m.w, p));
}

float4 project(Pose pose, float4 p, float jointWeight)
{
    float4 skinned = lerp(apply(pose.a, p), apply(pose.b, p), jointWeight);
    float4 world = apply(pose.model, skinned);
    precise float4 eye = apply(pose.view, world);
    precise float4 clip = apply(pose.projection, eye);
    return clip;
}

[shader("vertex")]
float4 surface(uint id : SV_VertexID,
               [[vk::location(0)]] out float2 obj : TEXCOORD0,
               [[vk::location(1)]] out float2 across : TEXCOORD1,
               [[vk::location(2)]] out float4 previous : TEXCOORD2) : SV_Position
{
    // Same rest shape and texture coordinates as the T3 reference.
    float2 corner = float2((id == 1 || id == 3 || id == 5) ? 1 : 0,
                           (id == 2 || id == 4 || id == 5) ? 1 : 0);
    obj = (corner * float2(3, 2) - float2(1, .5)) * drawable.dimensions.xy;
    across = 0;
    float4 p = float4(obj, drawable.dimensions.z, 1);
    float jointWeight = .25 + .5 * corner.y;
    previous = project(drawable.previous, p, jointWeight);
    return project(drawable.current, p, jointWeight);
}

struct Metadata
{
    float4 displacement : SV_Target0;    // MIN(dx, dy, -dx, -dy)
    float4 observed : SV_Target1;        // ADD(one hot slot * current depth code)
    float4 predicted : SV_Target2;       // ADD(one hot slot * previous depth code)
};

[[vk::binding(1,0)]] Sampler2D<float> opaque;

bool finite4(float4 v)
{
    return all((asuint(v) & 0x7f800000u) != 0x7f800000u);
}

[shader("fragment")]
Metadata collect(float4 pixel : SV_Position, [[vk::location(2)]] float4 previous : TEXCOORD2)
{
    // All test surfaces have positive uniform alpha. Include even the ones
    // that did not win a stochastic depth sample.
    if (pixel.z >= opaque.Load(int3(int2(pixel.xy), 0))) discard;
    Metadata record;
    int slot = int(drawable.dimensions.w);
    bool assigned = slot >= 0 && slot < 4;
    float4 one = 0;
    one[clamp(slot, 0, 3)] = 1;
    // A single contribution is in [2,3]. Duplicates sum to >= 4 and
    // cannot look like any single layer. Poison the slot on overflow.
    record.observed = assigned ? one * (2 + pixel.z) : float4(4);
    record.predicted = float4(4);
    record.displacement = float4(-65504);
    if (assigned && finite4(previous) && previous.w > 0)
    {
        float3 ndc = previous.xyz / previous.w;
        if (all(ndc >= -1) && all(ndc.xy < 1) && ndc.z <= 1)
        {
            float2 d = (.5 + ndc.xy * .5) * drawable.dimensions.xy - pixel.xy;
            // Round tiny raster interpolation noise before the half store.
            // At -0.5 px even a few float ULPs can select the next half
            // value towards zero. Keep 16 subdivisions of the filter snap.
            d = round(d * 1024) / 1024;
            record.displacement = float4(d, -d);
            record.predicted = one * (2.5 + .5 * ndc.z);
        }
    }
    return record;
}

[[vk::binding(2,0)]] Sampler2D<float4> bounds;
[[vk::binding(3,0)]] Sampler2D<float4> prediction;
[[vk::binding(4,0)]] Sampler2D<float4> prior;

[shader("fragment")]
float4 validate(float4 pixel : SV_Position) : SV_Target
{
    int3 p = int3(int2(pixel.xy), 0);
    float4 range = bounds.Load(p);
    float4 expected = prediction.Load(p);
    if (!finite4(range) || !finite4(expected) || any(expected > 3) ||
        !any(expected > 0) || any(range.xy > -range.zw)) return 0;
    float2 d = .5 * (range.xy - range.zw);
    float spread = length(range.xy + range.zw);
    uint width, height;
    prior.GetDimensions(width, height);
    int2 size = int2(width, height);
    float2 u = pixel.xy + d;
    if (any(u < 0) || any(u >= size)) return 0;
    // Validate even the negative lobes of the Catmull-Rom history filter.
    // Exact whole-pixel displacement needs only one previous texel.
    int2 n = int2(u);
    float2 frac = u - float2(n) - .5;
    int2 b = n - int2(frac.x < 0, frac.y < 0);
    bool2 whole = abs(frac) < (1.0 / 64.0);
    int2 lo = select(whole, n, b - 1);
    int2 hi = select(whole, n, b + 2);
    for (int y = lo.y; y <= hi.y; ++y)
    for (int x = lo.x; x <= hi.x; ++x)
    {
        float4 old = prior.Load(int3(clamp(int2(x,y), int2(0), size - 1), 0));
        if (!finite4(old) || any(abs(old - expected) > 1e-5)) return 0;
    }
    return float4(d, spread, 1);
}

// Diagnostic only. T3's window depths are 0.65, 0.725 and 0.8.
[[vk::binding(5,0)]] Sampler2DMS<float> stochasticDepth;

[shader("fragment")]
float4 middleWins(float4 pixel : SV_Position) : SV_Target
{
    float count = 0;
    for (int i = 0; i < 8; ++i)
        if (abs(stochasticDepth.Load(int2(pixel.xy), i) - .725) < .001) count += 1;
    return float4(count, 0, 0, 0);
}
