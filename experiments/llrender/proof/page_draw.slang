// SPDX-License-Identifier: GPL-3.0-or-later
// Independent virtual shadow caster. Attribute 2 is constant per page.
// The light-relative vertex buffer is shared between both submission paths.
#include "point.slang"

struct Hit {
    float4 position : SV_Position;
    float3 tint : TEXCOORD0;
    nointerpolation uint2 destination : TEXCOORD1;
};

[shader("vertex")]
Hit pageVertex(float3 p : POSITION, float3 t : COLOR, uint4 address : TEXCOORD0) {
    Hit o;
    o.position = clipPoint(p,address.x);
    o.tint = t;
    o.destination = address.yz;
    return o;
}

[shader("fragment")]
void solid() {}
