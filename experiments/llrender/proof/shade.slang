// SPDX-License-Identifier: GPL-3.0-or-later
// Independent extension fixture. A two-sided open cylinder surrounds the
// source. Every covered texel has exactly one forward exit from the shade.
#include "point.slang"

struct Exit {
    float4 position : SV_Position;
    float height : TEXCOORD0;
};

[shader("vertex")]
Exit shadeVertex(float3 p : POSITION, uint page : TEXCOORD0) {
    Exit hit;
    hit.position = clipPoint(p, page);
    hit.height = p.y;
    return hit;
}

[shader("fragment")]
float4 shadeExit(Exit hit) : SV_Target {
    float h = abs(hit.height);
    float3 fabric = float3(.82, .55, .28);
    float3 band = float3(.22, .11, .08);
    // Clip W is axial distance. The fragment receives its reciprocal.
    return float4(h >= .30 && h < .375 ? band : fabric, 1.0 / (hit.position.w * f));
}
