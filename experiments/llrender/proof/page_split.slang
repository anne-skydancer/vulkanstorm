// SPDX-License-Identifier: GPL-3.0-or-later
// Keys 0..29 hold current overlays. Keys 30..59 address the same
// virtual coordinates in the static partition of the physical pool.
#define SPLIT_PAGES 1
#include "page_resolve.slang"

bool pairAt(uint key, uint3 expected, out uint4 overlay, out uint4 stationary) {
    overlay = pages[key];
    stationary = pages[30+key];
    return depthReady(overlay,uint3(expected.xy,requiredCaster[key])) &&
           depthReady(stationary,uint3(expected.xy,requiredCaster[30+key])) &&
           (overlay.x & 255) != (stationary.x & 255);
}

// Each partition owns a separate sheet range. Aliased tint is unusable,
// even when both headers have valid, disjoint depth slots.
bool overlap(uint a, uint b) {
    uint na = min(sheetCount(a),2u), nb = min(sheetCount(b),2u);
    uint x = a >> 10, y = b >> 10;
    return na != 0 && nb != 0 && x < y+nb && y < x+na;
}
