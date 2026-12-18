// SPDX-License-Identifier: GPL-3.0-or-later
// Fixed projection for this fixture. The writer and receiver must agree.
public static const uint side = 64;
public static const float n = 0.05;
public static const float f = 16.0;

// X wins ties, then Y. The point at the light is handled by the caller.
public uint faceOf(float3 v) {
    float3 a = abs(v);
    if (a.x >= max(a.y,a.z)) return v.x >= 0 ? 0 : 1;
    if (a.y >= a.z) return v.y >= 0 ? 2 : 3;
    return v.z >= 0 ? 4 : 5;
}
public float3 project(uint face, float3 v) {
    switch (face) {
        case 0: return float3(-v.z, -v.y,  v.x);
        case 1: return float3( v.z, -v.y, -v.x);
        case 2: return float3( v.x,  v.z,  v.y);
        case 3: return float3( v.x, -v.z, -v.y);
        case 4: return float3( v.x, -v.y,  v.z);
        default:return float3(-v.x, -v.y, -v.z);
    }
}
public float3 unproject(uint face, float2 p) {
    switch (face) {
        case 0: return float3( 1,   -p.y, -p.x);
        case 1: return float3(-1,   -p.y,  p.x);
        case 2: return float3( p.x,  1,    p.y);
        case 3: return float3( p.x, -1,   -p.y);
        case 4: return float3( p.x, -p.y,  1);
        default:return float3(-p.x, -p.y, -1);
    }
}
public float depthNumerator(float d) { return n * (f - d) / (f - n); }

public uint addressOf(uint2 xy, uint layer) {
    return (layer*side+xy.y)*side+xy.x;
}
