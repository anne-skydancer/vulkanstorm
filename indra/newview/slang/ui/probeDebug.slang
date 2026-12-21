// SPDX-License-Identifier: GPL-3.0-or-later
// The display program must agree with the class of the linked probe helper.
// Class 2 has no local probe volume data.
#ifdef UI_PROBE_DEBUG
struct ProbeVolumes
{
    float4x4 refBox[256];
    float4x4 heroBox;
    float4 refSphere[256];
    float4 refParams[256];
    float4 heroSphere;
    int4 refIndex[256];
    int4 refNeighbor[1024];
    int4 refBucket[256];
    int refmapCount;
    int heroShape;
    int heroMipCount;
    int heroProbeCount;
};
struct Camera
{
    float4x4 inv_proj;
};
[[vk::binding(0, 0)]] Sampler2D<float4> depthMap;
[[vk::binding(6, 0)]] ConstantBuffer<Camera> camera;
[[vk::binding(7, 0)]] ConstantBuffer<ProbeVolumes> volumes;

// Blend inside each branch. Selecting a colour and blending afterwards
// changes multiply-add contraction on some drivers.
void sphere(inout float4 result, float4 bound, float3 direction, float surface)
{
    float along = dot(bound.xyz, direction);
    float perpendicular2 = dot(bound.xyz, bound.xyz) - along * along;
    float radius2 = bound.w * bound.w;
    if (perpendicular2 > radius2) return;
    float halfChord = sqrt(radius2 - perpendicular2);
    float hits[2] = {along - halfChord, along + halfChord};
    for (int i = 0; i < 2; ++i)
    {
        if (hits[i] > 0)
        {
            if (hits[i] > surface)
            {
                float fade = 0.125 / ((hits[i] - surface) * 0.125 + 1);
                result += float4(0, 0, fade, fade) * (1 - min(result.a, 1));
            }
            else
            {
                result += float4(0.25, 0.25, 0, 0.25) * (1 - min(result.a, 1));
            }
        }
    }
}

void boxLayer(inout float4 result, float3 eye, float3 direction, float hit, float3 surface)
{
    float3 offset = (eye + direction * hit) - eye;
    float3 visible = surface - eye;
    if (dot(offset, offset) > dot(visible, visible))
    {
        float fade = 0.125 / ((length(offset) - length(visible)) * 0.5 + 1);
        result += float4(0, 0, fade, fade) * (1 - min(result.a, 1));
    }
    else
    {
        result += float4(0.25, 0.25, 0, 0.25) * (1 - min(result.a, 1));
    }
}

void box(inout float4 result, float4x4 local, float3 point)
{
    float3 eye = mul(float4(0, 0, 0, 1), local).xyz;
    float3 surface = mul(float4(point, 1), local).xyz;
    float3 direction = normalize(surface - eye);
    float3 reciprocal = 1.0 / direction;
    float3 midpoint = -reciprocal * eye;
    float3 extent = abs(reciprocal);
    float3 a = midpoint - extent;
    float3 b = midpoint + extent;
    float nearSide = max(max(a.x, a.y), a.z);
    float farSide = min(min(b.x, b.y), b.z);
    if (nearSide > farSide || farSide < 0) return;
    boxLayer(result, eye, direction, nearSide < 0 ? farSide : nearSide, surface);
    if (nearSide > 0) boxLayer(result, eye, direction, farSide, surface);
}
#endif

[shader("fragment")]
float4 reflectionprobeF(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    float4 result = 0;
#ifdef UI_PROBE_DEBUG
    float depth = depthMap.Sample(vary_fragcoord).x;
    float3 ndc = 2.0 * float3(vary_fragcoord, depth) - 1;
    float4 eye = mul(float4(ndc, 1), camera.inv_proj);
    float3 point = eye.xyz / eye.w;
    float3 direction = normalize(point);
    float surface = length(point);
    // The global probe at zero and automatic volumes have no debug shell.
    for (int i = 1; i < volumes.refmapCount; ++i)
    {
        int priority = volumes.refIndex[i].w;
        if (priority < 0) box(result, volumes.refBox[i], point);
        if (priority > 0) sphere(result, volumes.refSphere[i], direction, surface);
    }
#endif
    return max(result, 0);
}
