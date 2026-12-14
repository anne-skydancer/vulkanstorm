/**
 * @file class1/windlight/nightSkyF.glsl
 * @brief Stage AT2-2: real night sky (catalogue stars + Milky Way) with physical T extinction and float-sky glare
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Vulkanstorm Viewer Source Code
 * Copyright (C) 2026, Anne Skydancer
 *
 * Linked into deferred/softenLightF.glsl so the real night sky is evaluated in float in the lighting pass
 * against the exact float sky radiance (no 8-bit twilight clamping) with chromatic atmospheric extinction
 * from the clear-day transmittance table T(0, d.z) / T(0, 1.0).
 */

#define NIGHT_SKY_FACE_CELLS 24       // llnightsky.h FACE_CELLS
#define NIGHT_SKY_MARGIN 0.021        // llnightsky.h MARGIN (radians)
#define NIGHT_SKY_CELLS_WIDTH 64      // lldrawpoolwlsky.cpp, texels per row
#define NIGHT_SKY_STARS_WIDTH 1024    // lldrawpoolwlsky.cpp, texels per row
#define NIGHT_SKY_MAX_PER_CELL 96
#define NIGHT_SKY_MW_GLOW 0.12
#define NIGHT_SKY_MW_GRAIN_SIGMA 0.6
#define NIGHT_SKY_MW_HAZE 0.45
#define NIGHT_SKY_MW_POINTS 2.0
#define NIGHT_SKY_MW_POINT_MEAN_MIN 0.6
#define NIGHT_SKY_MW_WIDTH 2048
#define NIGHT_SKY_MW_HEIGHT 512
#define NIGHT_SKY_MW_REACH 0.785398163 // 45 degrees

uniform sampler2D night_sky_cells;      // R32F: the first star of each cell, then the end
uniform sampler2D night_sky_stars;      // RGBA32F: per star, direction + intensity, colour + size
uniform usampler2D night_sky_milky_way; // R32UI: glow, grain, colour (llnightsky.h parseMilkyWay)
uniform vec3 night_sky_axes[3];         // region directions of the catalogue's x, y and z axes
uniform vec4 night_sky_params;          // x gain (0: off), y Milky Way strength, z time (s)

vec3 at_trans_ground(float mu);

int night_sky_cell(vec3 q)
{
    vec3 a = abs(q);
    int face;
    vec2 uv;
    float m;
    if (a.x >= a.y && a.x >= a.z)
    {
        face = q.x >= 0.0 ? 0 : 1;
        uv = q.yz;
        m = a.x;
    }
    else if (a.y >= a.z)
    {
        face = q.y >= 0.0 ? 2 : 3;
        uv = q.xz;
        m = a.y;
    }
    else
    {
        face = q.z >= 0.0 ? 4 : 5;
        uv = q.xy;
        m = a.z;
    }
    float n = float(NIGHT_SKY_FACE_CELLS);
    ivec2 c = ivec2(clamp(floor((uv / max(m, 1e-20) * 0.5 + 0.5) * n), vec2(0.0), vec2(n - 1.0)));
    return face * NIGHT_SKY_FACE_CELLS * NIGHT_SKY_FACE_CELLS + c.y * NIGHT_SKY_FACE_CELLS + c.x;
}

int night_sky_offset(int i)
{
    return int(texelFetch(night_sky_cells, ivec2(i % NIGHT_SKY_CELLS_WIDTH, i / NIGHT_SKY_CELLS_WIDTH), 0).r);
}

vec4 night_sky_texel(int i)
{
    return texelFetch(night_sky_stars, ivec2(i % NIGHT_SKY_STARS_WIDTH, i / NIGHT_SKY_STARS_WIDTH), 0);
}

uvec3 night_sky_pcg3(uvec3 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> uvec3(16u);
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return v;
}

vec3 night_sky_mw_texel(int x, int y)
{
    int xi = (x + NIGHT_SKY_MW_WIDTH) % NIGHT_SKY_MW_WIDTH;
    int yi = clamp(y, 0, NIGHT_SKY_MW_HEIGHT - 1);
    uint t = texelFetch(night_sky_milky_way, ivec2(xi, yi), 0).r;
    return vec3(float(t & 255u), float((t >> 8u) & 255u), float((t >> 16u) & 255u));
}

vec3 night_sky_mw(vec3 q, vec3 ax, vec3 ay, float pixel)
{
    vec3 m0 = vec3(-0.0548756, -0.8734371, -0.4838350);
    vec3 m1 = vec3(0.4941094, -0.4448296, 0.7469822);
    vec3 m2 = vec3(-0.8676661, -0.1980764, 0.4559838);
    vec3 g = vec3(dot(m0, q), dot(m1, q), dot(m2, q));
    float b = asin(clamp(g.z, -1.0, 1.0));
    if (abs(b) >= NIGHT_SKY_MW_REACH)
    {
        return vec3(0.0);
    }
    float l = atan(g.y, g.x);
    vec2 uv = vec2((l / 6.28318531 + 0.5) * float(NIGHT_SKY_MW_WIDTH),
                   (b / NIGHT_SKY_MW_REACH * 0.5 + 0.5) * float(NIGHT_SKY_MW_HEIGHT)) - 0.5;
    ivec2 i = ivec2(floor(uv));
    vec2 f = uv - floor(uv);
    vec3 t = mix(mix(night_sky_mw_texel(i.x, i.y), night_sky_mw_texel(i.x + 1, i.y), f.x),
                 mix(night_sky_mw_texel(i.x, i.y + 1), night_sky_mw_texel(i.x + 1, i.y + 1), f.x), f.y);
    if (t.x + t.y < 0.5)
    {
        return vec3(0.0);
    }
    float glow = (t.x / 255.0) * (t.x / 255.0);
    float warm = clamp((t.z / 100.0 - 0.45) / 0.9, 0.0, 1.0);
    vec3 tint = mix(vec3(0.82, 0.88, 1.0), vec3(1.0, 0.87, 0.70), warm);
    vec3 light = tint * glow * NIGHT_SKY_MW_GLOW;

    float cell = NIGHT_SKY_MW_REACH * 2.0 / float(NIGHT_SKY_MW_HEIGHT * 2);
    float sparkle = 1.0 - smoothstep(0.8 * cell, 1.6 * cell, pixel);
    float p = 1.0 - exp(-(glow * NIGHT_SKY_MW_POINTS + t.y / 16.0 / 4.0));
    if (sparkle <= 0.0 || p < 0.002)
    {
        return light;
    }
    vec3 east = vec3(-sin(l), cos(l), 0.0);
    vec3 north = vec3(-sin(b) * cos(l), -sin(b) * sin(l), cos(b));
    vec3 gx = vec3(dot(m0, ax), dot(m1, ax), dot(m2, ax));
    vec3 gy = vec3(dot(m0, ay), dot(m1, ay), dot(m2, ay));
    mat2 j = mat2(vec2(dot(east, gx), dot(north, gx)), vec2(dot(east, gy), dot(north, gy)));
    float det = j[0].x * j[1].y - j[1].x * j[0].y;
    if (abs(det) < 1e-20)
    {
        return light;
    }
    mat2 inv = mat2(vec2(j[1].y, -j[0].y), vec2(-j[1].x, j[0].x)) * (1.0 / det);
    vec2 c = uv * 2.0 + 0.5;
    ivec2 base = ivec2(floor(c)) - 1;
    float reach = cell * max(cos(b), 0.1) / max(pixel, 1e-9);
    vec3 field = vec3(0.0);
    for (int k = 0; k < 9; k++)
    {
        ivec2 ci = base + ivec2(k % 3, k / 3);
        uvec3 h = night_sky_pcg3(uvec3(uint((ci.x + NIGHT_SKY_MW_WIDTH * 2) % (NIGHT_SKY_MW_WIDTH * 2)), uint(ci.y + 4), 0x5717u));
        vec3 r = vec3(h & uvec3(0xffffu)) / 65535.0;
        if (r.z >= p)
        {
            continue;
        }
        vec2 d = (vec2(ci) + r.xy - c) * vec2(cell * cos(b), cell);
        vec2 px = inv * d;
        float r2 = dot(px, px) / (NIGHT_SKY_MW_GRAIN_SIGMA * NIGHT_SKY_MW_GRAIN_SIGMA);
        float fade = 1.0 - smoothstep(0.5 * reach, reach, sqrt(dot(px, px)));
        if (r2 < 9.0 && fade > 0.0)
        {
            float u = mix(0.0316, 1.0, float(h.z >> 16u) / 65535.0);
            float w = 0.518 * pow(u, -0.6);
            float hue = float((h.x >> 16u) & 255u) / 255.0 - 0.5;
            field += w * fade * exp(-0.5 * r2) * (vec3(1.0) + vec3(0.12, 0.0, -0.12) * hue);
        }
    }
    float cells = abs(det) / (cell * cell * max(cos(b), 0.1));
    float kept = 0.75 * reach / NIGHT_SKY_MW_GRAIN_SIGMA;
    float area = 6.2831853 * NIGHT_SKY_MW_GRAIN_SIGMA * NIGHT_SKY_MW_GRAIN_SIGMA * (1.0 - exp(-0.5 * kept * kept));
    float mean = max(p * area * cells, NIGHT_SKY_MW_POINT_MEAN_MIN);
    vec3 points = mix(vec3(1.0), field / mean, sparkle);
    return light * (NIGHT_SKY_MW_HAZE + (1.0 - NIGHT_SKY_MW_HAZE) * points);
}

// Stars and Milky Way in region direction d (unit, x east, y north, z up), linear.
// AT2-2: chromatic extinction is T(0, d.z) / T(0, 1.0) from the transmittance table, and glare uses
// the exact float sky radiance background.
vec3 at_night_sky(vec3 d, vec3 dx, vec3 dy, float pixel, vec3 background)
{
    float gain = night_sky_params.x;
    if (gain <= 0.0 || d.z <= 0.0)
    {
        return vec3(0.0);
    }
    vec3 ext_dir = at_trans_ground(d.z);
    vec3 ext_zen = max(at_trans_ground(1.0), vec3(1e-6));
    vec3 extinction = clamp(ext_dir / ext_zen, vec3(0.0), vec3(1.0));
    float ext_max = max(extinction.r, max(extinction.g, extinction.b));
    float glow = dot(background, vec3(0.2126, 0.7152, 0.0722)) / 0.045;
    float glow2 = glow * glow;
    float glare = 1.0 / (1.0 + glow2 * glow2);
    if (gain * ext_max * glare < 0.003)
    {
        return vec3(0.0);
    }
    vec3 q = vec3(dot(d, night_sky_axes[0]), dot(d, night_sky_axes[1]), dot(d, night_sky_axes[2]));
    float t = night_sky_params.z;
    int cell = night_sky_cell(q);
    int first = night_sky_offset(cell);
    int last = min(night_sky_offset(cell + 1), first + NIGHT_SKY_MAX_PER_CELL);
    vec3 sum = vec3(0.0);
    for (int i = first; i < last; i++)
    {
        vec4 pos = night_sky_texel(2 * i);
        vec4 col = night_sky_texel(2 * i + 1);
        float sigma = min(pixel * col.w, NIGHT_SKY_MARGIN / 12.0);
        vec3 off = q - pos.xyz;
        float r2 = dot(off, off) / (sigma * sigma);
        if (pos.w > 0.3 && r2 < 144.0)
        {
            sum += col.rgb * (pos.w - 0.3) * 0.05 * exp(-0.5 * r2 / 16.0);
        }
        if (r2 < 9.0)
        {
            float seed = float(night_sky_pcg3(uvec3(ivec3(floor(pos.xyz * 4096.0)) + ivec3(8192))).x >> 8u) / 16777216.0;
            float depth = mix(0.35, 0.05, clamp(d.z * 2.0, 0.0, 1.0));
            float wave = sin(t * (2.3 + 3.1 * seed) + seed * 40.0) * sin(t * (0.9 + 1.3 * seed) + seed * 17.0);
            sum += col.rgb * pos.w * exp(-0.5 * r2) * (1.0 + depth * wave);
        }
    }
    if (night_sky_params.y > 0.0)
    {
        vec3 ax = vec3(dot(dx, night_sky_axes[0]), dot(dx, night_sky_axes[1]), dot(dx, night_sky_axes[2]));
        vec3 ay = vec3(dot(dy, night_sky_axes[0]), dot(dy, night_sky_axes[1]), dot(dy, night_sky_axes[2]));
        sum += night_sky_mw(q, ax, ay, pixel) * night_sky_params.y;
    }
    return sum * gain * extinction * glare;
}
