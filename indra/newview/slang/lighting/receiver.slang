// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef DIRECTIONAL
#include "../lamp.slang"
#endif
#include "screen.slang"
#if PACKET
#include "../lampPacket.slang"
#endif

cbuffer Receiver
{
    float spot_shadow_reach;
#if PACKET
    float4 lampData[352];
#else
#ifdef DIRECTIONAL
    float3 primary_light_dir;
    float primary_shadow_strength;
    float2 shadow_res;
    float4x4 shadow_matrix[6];
    float4 shadow_clip;
    float shadow_light_size;
    int shadow_st_frame;
#else
    int4 proxyBounds[6];
    float proxyFar;
#endif
    float4x4 proj_shadow_matrix;
    float4 proj_shadow_tile;
    float2 proj_shadow_light_size;
    float3 proj_shadow_origin;
    float4 proj_shadow_grid;
    float4 proj_shadow_cells[16];
#endif
};

float normalOffset() { __intrinsic_asm "(SHADOW_NORMAL_OFFSET_TEXELS)"; }
float depthBias() { __intrinsic_asm "(SHADOW_BIAS_TEXELS)"; }
float3 offsetPosition(float3 p, float3 n, float slope, float texel)
{
    __intrinsic_asm "shadowNormalOffsetPos";
}

// See lllamp::Packet. A scalar lamp uses the same receiver and filter
// without the per-instance lookup or the packet's transmission slots.
#if PACKET
float4 field(int i) { return lampData[packetStart() + i]; }
float4x4 shadowMatrix() { return float4x4(field(3), field(4), field(5), field(6)); }
float4 shadowTile() { return field(7); }
float4 shadowGrid() { return field(8); }
float3 shadowOrigin() { return field(9).xyz; }
float2 lightSize() { return field(2).zz; }
float4 cellTile(int index) { return field(10 + index); }
float lampTintAt(int cell) { return field(40 + cell / 4)[cell % 4]; }
#else
float4x4 shadowMatrix() { return proj_shadow_matrix; }
float4 shadowTile() { return proj_shadow_tile; }
float4 shadowGrid() { return proj_shadow_grid; }
float3 shadowOrigin() { return proj_shadow_origin; }
float2 lightSize() { return proj_shadow_light_size; }
float4 cellTile(int index) { return proj_shadow_cells[index]; }
float lampTintAt(int cell) { return 0.; }
#endif
#include "filter.slang"

#ifndef DIRECTIONAL
float proxyLookup(float2 pixel, int face, float axial)
{
#if PACKET
    float farZ = field(2).w;
#else
    float farZ = proxyFar;
#endif
    if (farZ <= 0.) return 1.;
#if PACKET
    int4 bounds = int4(field(26 + face));
    int layer = int(lampIndex(field(9).w, uint(face)));
#else
    int4 bounds = proxyBounds[face];
    int layer = face;
#endif
    if (bounds.z == 0 || any(pixel < float2(bounds.xy)) || any(pixel >= float2(bounds.zw))) return 1.;
    return proxyVisibility(pixel, layer, axial, farZ);
}

float3 faceVector(float3 v, int face)
{
    if (face == 0) return float3(v.x, v.y, -v.z);
    if (face == 1) return v.zyx;
    if (face == 2) return float3(-v.z, v.y, -v.x);
    if (face == 3) return v.xzy;
    if (face == 4) return float3(v.x, -v.z, -v.y);
    return float3(-v.x, v.y, v.z);
}

int selectFace(float3 local)
{
    float3 a = abs(local);
    if (a.z >= a.x && a.z >= a.y) return local.z <= 0 ? 0 : 5;
    if (a.x >= a.y) return local.x >= 0 ? 1 : 2;
    return local.y >= 0 ? 3 : 4;
}

Visibility sampleLampCube(float3 pixel, float3 norm, float2 screen, float fade)
{
    float4 grid = shadowGrid();
    float nearD = grid.y, farD = grid.z;
    float4x4 m = shadowMatrix();
    float3 local = mul(float4(pixel, 1), m).xyz;
    int face = selectFace(local);
    float3 fp = faceVector(local, face);
    if (fp.z <= nearD || fp.z >= farD) return 1;
    float4 cell = cellTile(face);
    if (cell.z <= 0) return 1;

    float texel = (2 * fp.z) / max(cell.w, 1.);
    float3 light = normalize(shadowOrigin() - pixel);
    float sine;
    float3 n = receiverGeometry(screen, pixel, norm, light, sine);
    float cosine = dot(n, light);
    float lit = smoothstep(-.05, .25, cosine);
    float term = smoothstep(-.15, .05, cosine) * (1 - lit);
    float3 p = pixel + n * (clamp(normalOffset() * texel, .008, .025) * sine * lit)
                    + light * (clamp(.75 * texel, .008, .02) * term);

    // Normal bias can cross a cube seam. Select again before both reads.
    local = mul(float4(p, 1), m).xyz;
    face = selectFace(local);
    fp = faceVector(local, face);
    if (fp.z <= nearD || fp.z >= farD) return 1;
    cell = cellTile(face);
    if (cell.z <= 0) return 1;
    float4 tile = float4(cell.xyz, shadowTile().w);
    float side = cell.z, interior = max(cell.w, 1.);
    float2 ndc = fp.xy / fp.z;
    float2 uv = .5 + .5 * ndc * (interior / side);
    float range = max(farD - nearD, 1.e-4);
    float c1 = (nearD * farD) / range;
    float z = (farD * (fp.z - nearD)) / (range * fp.z);
    float3 nf = faceVector(mul(n, float3x3(m)), face);
    float denom = nf.x * ndc.x + nf.y * ndc.y + nf.z;
    float2 slope = 0;
    if (abs(denom) > 1.e-4)
    {
        slope = clamp(-nf.xy * (2 * c1 * side / (interior * fp.z * denom)), -1.e4, 1.e4);
        slope = solidSlope(slope, cosine);
    }
    float kn = .5 * interior;
    float texelZ = c1 / (kn * fp.z);
    float2 pen = (.5 / c1) * lightSize() * kn;
    float2 kmax = clamp(maximumMetres * kn / fp.z, minimumRadius, maximumRadius);
    Visibility shadow = stSpotFilterTile(uint(lampTintAt(face)), tile, float3(uv, z), slope,
                                         depthBias() * texelZ, texelZ, pen, kmax);
    shadow *= proxyLookup(271.5 + 256. * ndc, face, fp.z);
    return lerp(Visibility(1.), shadow, fade);
}
#endif

float2 planeSlope(float4x4 m, float3 p, float3 norm, float3 c)
{
    if (dot(norm, norm) < 1.e-8) return 0;
    float3 n = normalize(norm);
    float3 u = normalize(cross(n, abs(n.x) < .9 ? float3(1, 0, 0) : float3(0, 1, 0)));
    float3 v = cross(n, u);
    float4 a = mul(float4(p + u * .05, 1), m);
    float4 b = mul(float4(p + v * .05, 1), m);
    float3 d1 = a.xyz / a.w - c;
    float3 d2 = b.xyz / b.w - c;
    float det = d1.x * d2.y - d1.y * d2.x;
    if (abs(det) < 1.e-14) return 1.e4;
    float2 slope = float2(d1.z * d2.y - d1.y * d2.z, d1.x * d2.z - d1.z * d2.x) / det;
    return clamp(slope, -1.e4, 1.e4);
}

int selectCell(float2 uv, out float4 tile, out float2 tileUV, out float2 resolution, out float2 scale)
{
    float4 grid = shadowGrid();
    float2 cell = clamp(floor(uv * grid.xy), 0., grid.xy - 1.);
    int index = int(cell.y) * 4 + int(cell.x);
    float4 entry = cellTile(index);
    tile = float4(entry.xyz, shadowTile().w);
    float k = entry.w / max(entry.z, 1.);
    tileUV = (uv * grid.xy - cell) * k + grid.z / max(entry.z, 1.);
    resolution = grid.xy * entry.w;
    scale = grid.xy * k;
    return entry.z > 0 ? index : -1;
}

Visibility sampleProjectorShadow(float3 pixel, float3 norm, float2 screen)
{
    __requirePrelude("vec3 shadowNormalOffsetPos(vec3, vec3, float, float);");
    __requirePrelude("vec3 shadowReceiverGeometry(vec2, vec3, vec3, vec3, out float);");
#if PACKET
    __requirePrelude("flat in int lampOffset;");
#endif
    float reach = spot_shadow_reach > 1 ? spot_shadow_reach : 128;
    float fade = clamp((reach - length(pixel)) / (.2 * reach), 0., 1.);
    if (fade <= 0) return 1;
    float4 grid = shadowGrid();
#ifndef DIRECTIONAL
    if (grid.x < 0) return sampleLampCube(pixel, norm, screen, fade);
#endif
    float4x4 m = shadowMatrix();
    float4 sr = mul(float4(pixel, 1), m);
    if (sr.w <= 0) return 1;

    float4x4 rows = transpose(m);
    float4 r2 = rows[2], r3 = rows[3];
    float c0 = dot(r2.xyz, r3.xyz) / dot(r3.xyz, r3.xyz);
    float c1 = c0 * r3.w - r2.w;
    float2 k = float2(length(rows[0].xyz - .5 * r3.xyz), length(rows[1].xyz - .5 * r3.xyz));
    bool cells = grid.x * grid.y > 1.5;
    float4 tile = shadowTile();
    float2 res = tile.zz, scale = 1, uv;
    if (cells)
    {
        if (selectCell(sr.xy / sr.w, tile, uv, res, scale) < 0) return 1;
    }
    float kn = min(k.x * res.x, k.y * res.y);
    float texel = sr.w / kn;
    float3 light = normalize(shadowOrigin() - pixel);
    float sine;
    float3 n = receiverGeometry(screen, pixel, norm, light, sine);
    float3 pos;
    if (dot(n, light) <= 0.)
    {
        pos = pixel + light * max(1.5 * texel, .015);
        n = light;
    }
    else
    {
        pos = offsetPosition(pixel, n, sine, texel);
    }
    float4 s = mul(float4(pos, 1), m);
    if (s.w <= 0 || any(abs(s.xyz / s.w - .5) > .5)) return 1;
    float3 c = s.xyz / s.w;
    float3 tileCoord = c;
    int tintCell = 0;
    if (cells)
    {
        tintCell = selectCell(c.xy, tile, uv, res, scale);
        if (tintCell < 0) return 1;
        tileCoord = float3(uv, c.z);
        kn = min(k.x * res.x, k.y * res.y);
    }
    float texelZ = c1 / (kn * s.w);
    float2 pen = (.5 / c1) * lightSize() * k * res;
    float2 kmax = clamp(maximumMetres * k * res / s.w, minimumRadius, maximumRadius);
    float2 slope = planeSlope(m, pos, n, c) / scale;
#ifndef DIRECTIONAL
    if (grid.w > 0) slope = solidSlope(slope, dot(n, light));
#endif
    Visibility shadow = stSpotFilterTile(uint(lampTintAt(tintCell)), tile, tileCoord, slope,
                                         depthBias() * texelZ, texelZ, pen, kmax);
#ifndef DIRECTIONAL
    if (grid.w > 0) shadow *= proxyLookup(15.5 + 512. * c.xy, 0, s.w);
#endif
    return lerp(Visibility(1.), shadow, fade);
}

// The viewer links this as a fragment library without the validation entry.
[shader("fragment")]
Visibility checkReceiver(float3 p : TEXCOORD0, float3 n : TEXCOORD1, float2 uv : TEXCOORD2) : SV_Target
{
    return sampleProjectorShadow(p, n, uv);
}
