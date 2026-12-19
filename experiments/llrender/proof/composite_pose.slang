// SPDX-License-Identifier: GPL-3.0-or-later
// Generate one camera-independent, tightly packed local position stream.
// All shadow draws of the current pose share it across lamps and faces.
struct BindVertex {
    float4 position;
    uint4 joints;
    float4 weights;
};
struct Bone {
    float4 x;
    float4 y;
    float4 z;
};
[[vk::binding(1,0)]] StructuredBuffer<BindVertex> source;
[[vk::binding(2,0)]] StructuredBuffer<Bone> palette;
[[vk::binding(5,0)]] RWStructuredBuffer<float> positions;

[shader("vertex")]
float4 poseOnce(uint i : SV_VertexID) : SV_Position {
    BindVertex v = source[i];
    float3 xyz = 0;
    [ForceUnroll] for (int k=0;k<4;k++) {
        Bone b = palette[v.joints[k]];
        float3 p = float3(dot(v.position,b.x),dot(v.position,b.y),dot(v.position,b.z));
        xyz += v.weights[k]*p;
    }
    positions[3*i] = xyz.x;
    positions[3*i+1] = xyz.y;
    positions[3*i+2] = xyz.z;
    return float4(0,0,0,1);
}
