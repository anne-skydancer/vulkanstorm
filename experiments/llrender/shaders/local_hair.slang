// SPDX-License-Identifier: GPL-3.0-or-later
// Chapter 70. One conservative tile veto per 8 x 8 display pixels.
// Exact old/current depth equality is required even in a quiet tile.
#include "pose_reconstruct_measure.slang"

[[vk::binding(7,0)]] Sampler2D<float> oldOpaque;
[[vk::binding(8,0)]] Sampler2D<uint> dirtyTiles;

[shader("fragment")]
Measurement localMeasurement(float4 position : SV_Position)
{
    int2 p = int2(position.xy);
    Measurement m = posedMeasurement(position);
    if (m.mask.r > 0 && dirtyTiles.Load(int3(p / 8, 0)) == 0)
    {
        float depth = opaqueDepth.Load(int3(p, 0));
        float last = oldOpaque.Load(int3(p, 0));
        bool unchanged = depth >= 0 && depth <= 1 && depth == last;
        // The composite only distinguishes zero from nonzero. The resolve
        // recognizes .75 as same-pixel history, .875 as a forced rejection.
        m.mask.r = unchanged ? .75 : .875;
    }
    return m;
}
