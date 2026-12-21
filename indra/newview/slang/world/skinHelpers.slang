// SPDX-License-Identifier: GPL-3.0-or-later

// The display uploads three vec4s per joint. Slang rows describe the
// three basis columns, with one translation coordinate in each w.
struct UniformPose
{
    float3x4 matrices[110];
#ifdef DISPLAY_RING
    int selection;
#endif
};

[[vk::binding(5, 0)]] ConstantBuffer<UniformPose> pose;
#ifdef DISPLAY_RING
[[vk::binding(7, 0)]] StructuredBuffer<float3x4> posedJoints;
#endif

float3x4 fetchJoint(int index)
{
#ifdef DISPLAY_RING
    // Zero retains the uniform path for draws without a published range.
    int selection = pose.selection;
    if (selection != 0)
    {
        int first = selection >> 8;
        int last = (selection & 255) - 1;
        return posedJoints[first + min(index, last)];
    }
#endif
    return pose.matrices[index];
}

float4x4 objectPose(float4 packedWeights)
{
    float4 w = frac(packedWeights);
    int4 indices = int4(clamp(floor(packedWeights), 0.0, 109.0));
    w *= 1.0 / (w.x + w.y + w.z + w.w);
    // Select the source exactly once per influence. The rotation and
    // translation lanes use the same sum order as the display palette.
    float3x4 a = fetchJoint(indices.x), b = fetchJoint(indices.y);
    float3x4 c = fetchJoint(indices.z), d = fetchJoint(indices.w);
    float3x4 weighted = a * w.x + b * w.y + c * w.z + d * w.w;
    return float4x4(float4(weighted[0].xyz, 0), float4(weighted[1].xyz, 0),
                    float4(weighted[2].xyz, 0), float4(weighted[0].w, weighted[1].w, weighted[2].w, 1));
}

[shader("vertex")]
float4 checkPose([[vk::location(0)]] float3 point : POSITION,
                 [[vk::location(1)]] float4 influences : BLENDWEIGHT) : SV_Position
{
    return mul(float4(point, 1), objectPose(influences));
}
