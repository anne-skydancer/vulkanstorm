// SPDX-License-Identifier: GPL-3.0-or-later
// Keys 0..29 hold current overlays. Keys 30..59 address the same
// virtual coordinates in the static partition of the physical pool.
#define SPLIT_PAGES 1
#include "page_resolve.slang"

bool pairAt(uint key, uint3 expected, out uint4 overlay, out uint4 stationary) {
    overlay = pages[key];
    stationary = pages[30+key];
    return usable(overlay,uint3(expected.xy,requiredCaster[key])) &&
           usable(stationary,uint3(expected.xy,requiredCaster[30+key])) &&
           (overlay.x & 255) != (stationary.x & 255);
}

float3 pageFactor(uint4 page, uint2 xy, float distance) {
    float depth = depths.Load(int4(xy,page.x & 255,0));
    if (depthNumerator(distance)/distance < depth) return float3(0);
    uint count = sheetCount(page.x);
    if (count == 0) return float3(1);
    uint first = page.x >> 10;
    float3 value = through(first,xy,distance);
    if (count == 2) value *= through(first+1,xy,distance);
    return value;
}
