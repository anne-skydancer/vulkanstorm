// SPDX-License-Identifier: GPL-3.0-or-later
// Reuse the room's skinning path. All six 64x64 root faces use the
// handedness, near/far and reversed zero-to-one depth of point.slang.
#include "room.slang"

static const uint side = 64;

float depthNumerator(float d) { return .05 * (16.0 - d) / (16.0 - .05); }

struct CubeHit {
    float4 position : SV_Position;
    uint layer : SV_RenderTargetArrayIndex;
};

[shader("vertex")]
CubeHit batch(Vertex v) {
    CubeHit hit;
    hit.layer = v.instance.x;
    uint basis = 3 * (hit.layer % 6); // vectors.BASIS in forward, right, up order
    float3 ray = pose(v).position - frame[18 + hit.layer / 6].xyz;
    float d = dot(frame[basis].xyz, ray);
    hit.position = float4(dot(frame[basis + 1].xyz, ray), dot(frame[basis + 2].xyz, ray),
                          depthNumerator(d), d);
    return hit;
}

[shader("fragment")]
void opaque() {}

[[vk::binding(7,0)]] Sampler2DArray<float> stationary;
[[vk::binding(8,0)]] Sampler2DArray<float> overlay;
[[vk::binding(9,0)]] Sampler2DArray<float> replacement;

// For every tile, masks carries expected, dynamic and replacement revisions.
// Zero is unavailable. The static partition and lights are fixed in this test.
// Emit separate validity so an unserved tile cannot masquerade as fully lit.
[shader("compute")]
[numthreads(8,8,1)]
void receivers(uint3 id : SV_DispatchThreadID) {
    uint index = (id.z * side + id.y) * side + id.x;
    uint revision = masks[3 * id.z];
    int4 address = int4(id, 0);
    uint source = 0;
    float z = 0;
    if (revision != 0 && masks[3 * id.z + 1] == revision) {
        z = max(stationary.Load(address), overlay.Load(address));
        source = 1;
    } else if (revision != 0 && masks[3 * id.z + 2] == revision) {
        z = replacement.Load(address);
        source = 2;
    }
    uint blocked = 0;
    for (uint i = 0; i < 4; ++i) {
        float distance = float(1u << i);
        if (depthNumerator(distance) / distance < z) blocked |= 1u << i;
    }
    samples[index] = float4(z, float(blocked), float(source), 0);
}
