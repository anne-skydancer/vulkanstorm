// SPDX-License-Identifier: GPL-3.0-or-later
// Common query ABI. Each producer declares its own inputs in slots 0 and 1.
import shadow_math;

struct Query {
    float4 position;
    uint4 expected; // owner, light revision, caster revision, reserved
};

[[vk::binding(2,0)]] StructuredBuffer<uint4> pages; // physical layer, owner, light revision, caster revision
[[vk::binding(3,0)]] Sampler2DArray<float> depths;
[[vk::binding(4,0)]] StructuredBuffer<Query> queries;
[[vk::binding(5,0)]] RWStructuredBuffer<uint4> results;

bool valid(uint4 page, uint3 expected) {
    return page.x < 30 && all(page.yzw == expected);
}
