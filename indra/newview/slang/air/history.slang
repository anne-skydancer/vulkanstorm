// SPDX-License-Identifier: GPL-3.0-or-later
// The history lives at half resolution. The trace updates one of four
// half pixels per frame. A negative transmission denotes an absent ray.
struct History
{
    float4x4 cv_inv_vp;
    float4x4 cv_prev_vp;
    float4 cv_sizes;
    float4 cv_frame;
    float4 cv_delta;
};
[[vk::binding(5, 0)]] ConstantBuffer<History> frames;
[[vk::binding(1, 0)]] Sampler2D<float4> depthMap;
[[vk::binding(2, 0)]] Sampler2D<float4> cloud_vol_trace;
[[vk::binding(3, 0)]] Sampler2D<float4> cloud_vol_tdepth;
[[vk::binding(4, 0)]] Sampler2D<float4> cloud_vol_history;

uint2 checker(uint frame)
{
    uint phase = frame % 4;
    if (phase == 0) return uint2(0, 0);
    if (phase == 1) return uint2(1, 1);
    return phase == 2 ? uint2(1, 0) : uint2(0, 1);
}

bool nearSky(uint2 tile, int span)
{
    // The full-resolution target may be odd. Align the last half pixels
    // to the same full-resolution footprint as the checkerboard trace.
    int2 base = int2(tile) * span;
    base -= int2(base >= int2(frames.cv_sizes.zw)) & (int2(frames.cv_sizes.xy) & 1);
    float2 edge = max(frames.cv_sizes.xy - 1.0, 1.0);
    for (int y = 0; y <= span; y += 2)
    {
        for (int x = 0; x <= span; x += 2)
        {
            float2 center = clamp(float2(base + int2(x, y)), 1.0, edge);
            if (any(depthMap.GatherRed(center / frames.cv_sizes.xy) >= 1.0)) return true;
        }
    }
    return false;
}

float4 historyTap(int2 p, float4 fresh)
{
    float4 hit = cloud_vol_history.Load(int3(clamp(p, 0, int2(frames.cv_sizes.zw) - 1), 0));
    return hit.a < 0.0 ? fresh : hit;
}

float4 historyAt(float2 uv, float4 fresh)
{
    if (all(cloud_vol_history.GatherAlpha(uv) >= 0.0)) return cloud_vol_history.SampleLevel(uv, 0);
    float2 p = uv * frames.cv_sizes.zw - 0.5;
    int2 base = int2(floor(p));
    float2 weight = frac(p);
    float4 a = lerp(historyTap(base, fresh), historyTap(base + int2(1, 0), fresh), weight.x);
    float4 b = lerp(historyTap(base + int2(0, 1), fresh), historyTap(base + 1, fresh), weight.x);
    return lerp(a, b, weight.y);
}

[shader("fragment")]
float4 cloudsVolReconF(float4 pixel : SV_Position) : SV_Target
{
    uint2 halfPixel = uint2(pixel.xy);
    if (!nearSky(halfPixel, 2)) return float4(0, 0, 0, -1);
    int2 cell = int2(halfPixel / 2u);
    uint width, height;
    cloud_vol_trace.GetDimensions(width, height);
    int2 last = int2(width, height) - 1;
    float4 fresh = cloud_vol_trace.Load(int3(cell, 0));
    float4 low = fresh, high = fresh;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            if (x == 0 && y == 0) continue;
            int2 at = clamp(cell + int2(x, y), 0, last);
            float4 value = cloud_vol_trace.Load(int3(at, 0));
            if (value.a >= 0.0)
            {
                low = min(low, value);
                high = max(high, value);
            }
        }
    }
    float depth = cloud_vol_tdepth.Load(int3(cell, 0)).r;
    uint2 selected = min(uint2(cell) * 2u + checker(uint(frames.cv_frame.x)), uint2(frames.cv_sizes.zw) - 1u);
    float2 ndc = (float2(halfPixel) + 0.5) / frames.cv_sizes.zw * 2.0 - 1.0;
    float4 world = mul(float4(ndc, 1, 1), frames.cv_inv_vp);
    float3 ray = normalize(world.xyz / world.w);
    if (frames.cv_delta.w > 0.5) ray = normalize(ray * depth + frames.cv_delta.xyz);
    float4 previous = mul(float4(ray, 1), frames.cv_prev_vp);
    float2 uv = previous.xy / previous.w * 0.5 + 0.5;
    if (frames.cv_frame.y > 0.5 && previous.w > 0.0 && all(uv >= 0.0) && all(uv <= 1.0))
    {
        float4 old = clamp(historyAt(uv, fresh), low, high);
        return all(halfPixel == selected) ? lerp(old, fresh, 0.25) : old;
    }
    return fresh;
}

[shader("fragment")]
float4 cloudsVolCompositeF(float4 pixel : SV_Position) : SV_Target
{
    return cloud_vol_history.SampleLevel(pixel.xy / frames.cv_sizes.xy, 0.0);
}
