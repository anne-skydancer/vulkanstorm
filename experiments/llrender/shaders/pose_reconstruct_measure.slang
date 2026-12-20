// SPDX-License-Identifier: GPL-3.0-or-later
// Chapter 68. Per-pixel motion selection for the partial estimator.
#include "prefix_history.slang"

[[vk::binding(6,0)]] Sampler2DArray<uint> ranges;

[shader("fragment")]
Measurement posedMeasurement(float4 position : SV_Position)
{
    int2 p = int2(position.xy);
    uint2 q = uint2(ranges.Load(int4(p,0,0)),ranges.Load(int4(p,1,0)));
    uint mask = coverage.Load(int3(p,0));
    bool valid = (mask & 0x80000000u) == 0 && (mask & 0x00ffffffu) != 0 &&
        all(q != 0) && all(q != 0xffffffffu);
    float2 lo = float2(q & 65535) - 32768;
    float2 hi = 32768 - float2(q >> 16);
    float2 shift = abs((lo + hi) * .5);
    bool moving = valid && max(shift.x,shift.y) >= 16 && length(hi - lo) <= 256;
    return combine(position,moving);
}
