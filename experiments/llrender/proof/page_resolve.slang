// SPDX-License-Identifier: GPL-3.0-or-later
#define LOCAL_CASTER_REVISIONS 1

// For this single-light entry point use the spare query lanes for the
// two coordinates of an unoriented L1-normalized geometric normal.
// The upper hemisphere suffices since reversing a plane changes no hit.
float4 surfaceAt(float3 p, float2 xy) {
    float3 normal = float3(xy,1.0-abs(xy.x)-abs(xy.y));
    if (normal.z < -1e-6) return float4(0); // spherical control
    return float4(normal,dot(normal,p));
}

float receiverDistance(float4 surface, float3 ray, float reference, inout uint quality) {
    if (all(surface.xyz == 0)) return reference;
    float denom = dot(surface.xyz,ray);
    if (abs(denom) > 0.1*length(surface.xyz)*length(ray)) {
        float distance = surface.w / denom;
        if (distance > 0.5*reference && distance < 1.5*reference)
            return max(0.05,distance-0.001);
    }
    // Bound a grazing footprint, and expose every such fallback.
    quality |= 16;
    return reference;
}

#include "transmission.slang"
