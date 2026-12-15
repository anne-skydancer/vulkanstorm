/**
 * @file shadowStochasticUtil.glsl
 * @brief The Stochastic shadow method's shadow util (RenderShadowMethod 2)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Vulkanstorm Viewer Source Code
 * Copyright (C) 2026, Anne Skydancer
 *
 * Replaces deferred/shadowUtil.glsl for every program that links a shadow util when the method is
 * Stochastic (llviewershadermgr.cpp builds it only then; LLShaderMgr::attachShaderFeatures picks it).
 * Its only other source is the method-neutral SHADOW_COMMON block of shadowUtil.glsl (compiled alone, linked
 * next to this object).
 *
 * Per pixel, 8 rays toward points on the light's disc (the sun or moon: the angular size
 * shadow_light_size), each marched in a few steps through the
 * cascade's depth map, which is read as plain depth (the method switches the maps' compare mode off).
 * A ray is blocked when it crosses a stored surface between two nodes of its march, or is still behind
 * one at the end of it, the surface nearer the light than the receiver's plane at the texel read. The pixel's value is the fraction of free rays. The deferred sun pass
 * changes the rays every frame (shadow_st_frame) and the temporal resolve averages the frames; every
 * other program keeps shadow_st_frame at 0, which fixes each pixel's rays.
 * A projector is not marched and not looked up in the sun pass: spotLightF.glsl calls sampleProjectorShadow (the projector
 * shadow pool, PROJECTOR_SHADOW_POOL): a filtered lookup in the light's own tile of the pool's atlas (a blocker search, then a
 * percentage-closer filter on bilinear gathers, at a fixed disc in the tile's uv, so the value depends on the tile alone).
 * sampleSpotShadow, which the sun programs still call for their b and a channels, returns 1.
 */

#define ST_RAYS 8
#define ST_GOLDEN 2.39996323
#define ST_STEPS_MAX 8
#define ST_SUN_KERNEL_MIN 1.5      // map texels: receiver-level Vogel-disc floor so close blockers and diagonal edges filter smoothly without texel stair-stepping
// the projectors' filtered lookup (sampleProjectorShadow)
#define ST_SPOT_RADIUS_MAX_M 0.045 // metres at the receiver: the largest radius of the search and of the filter
#define ST_SPOT_KERNEL_TEXELS_MAX 12.0 // texels: the same radius never exceeds this, so the fixed gathers keep covering the disc (kCellGuard in llprojectorshadowpool.h must stay >= this + 2: static_assert there)
#define ST_SPOT_SEARCH 12          // rotated gathers of the blocker search
#define ST_SPOT_TAPS 32            // rotated bilinear gathers of the filter (penumbra pixels only)
#define ST_SPOT_KERNEL_MIN 1.0     // map texels: floor of the PCF filter radius (narrower edges use stRvVisibility)
#define ST_SPOT_PLANE_SLOPE 8.0    // texels of depth per texel of offset the receiver plane may lower a tap's reference by
// edge reconstruction (revectorization, stRv*): where the physical penumbra is narrower than ST_RV_HI (2.5 texels; it blends in from ST_RV_LO) the
// shadow map's silhouette is a staircase of the tile's texels; the lookup then fits a straight edge to it
#define ST_RV_S 24                 // texels: the run traversal's reach on each side of the receiver's texel
#define ST_RV_K 4                  // risers a side the line is fitted to
#define ST_RV_D 8                  // columns a side within which risers count
#define ST_RV_MIN 0.75             // texels: narrowest radius of the reconstructed edge (crisp straight edge, seamless transition to 1.0-texel PCF on curves)
#define ST_RV_LO 1.5               // texels: from this physical radius the result blends towards the percentage-closer filter ...
#define ST_RV_HI 2.5               // ... which it is from here on (the staircase is under the penumbra's blur)
#define ST_RV_PI 3.14159265

uniform sampler2D shadowMap0; // plain depth: the method sets the maps' compare mode off
uniform sampler2D shadowMap1;
uniform sampler2D shadowMap2;
uniform sampler2D shadowMap3;

uniform vec3 primary_light_dir;       // eye space, unit
uniform float primary_shadow_strength; // 1 full shadow, 0 none
uniform vec2 shadow_res;
uniform mat4 shadow_matrix[6];
uniform vec4 shadow_clip;
uniform float spot_shadow_bias;
uniform float spot_shadow_reach;

// angular size of the shadowing light, L = 2 tan(half angle): the physical sun times the sky's
// sun scale times RenderShadowLightSize (the moon uses the same size)
uniform float shadow_light_size;
// the frame of the rays' seeds; 0 fixes them (every program but the deferred sun pass)
uniform int shadow_st_frame;

// SHADOW_COMMON (shadowUtil.glsl, linked next to this object)
vec2 shadowUVScale(mat4 m);
float shadowDepthScale(mat4 m);
float shadowTexelMetres(mat4 m, vec2 res);
vec2 shadowPlaneGradient(mat4 m, vec3 n);
float shadowWorldBias(float texel_m, float s_z, float texels);
vec3 shadowNormalOffsetPos(vec3 pos, vec3 ng, float sin_theta, float texel_m);
vec3 shadowReceiverGeometry(vec2 pos_screen, vec3 pos, vec3 gnorm, vec3 light_dir, out float sin_theta);

float stIGN(vec2 p)
{
    return fract(52.9829189 * fract(0.06711056 * p.x + 0.00583715 * p.y));
}

// the rays' rotation and the step jitter of this pixel and frame
vec2 stNoise()
{
    vec2 p = gl_FragCoord.xy + 5.588238 * float(shadow_st_frame & 63);
    return vec2(stIGN(p), stIGN(p.yx + vec2(113.0, 71.0)));
}

// d(depth)/d(uv) of the plane of a perspective projector's receiver, from two tangent steps
vec2 stSpotGradient(mat4 m, vec3 pos, vec3 norm, vec3 c)
{
    if (dot(norm, norm) < 1.0e-8)
    {
        return vec2(0.0);
    }
    vec3 n = normalize(norm);
    vec3 t1 = normalize(cross(n, abs(n.x) < 0.9 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0)));
    vec3 t2 = cross(n, t1);
    vec4 a = m * vec4(pos + t1 * 0.05, 1.0);
    vec4 b = m * vec4(pos + t2 * 0.05, 1.0);
    vec3 d1 = a.xyz / a.w - c;
    vec3 d2 = b.xyz / b.w - c;
    float det = d1.x * d2.y - d1.y * d2.x;
    if (abs(det) < 1.0e-14)
    {
        return vec2(1.0e4);
    }
    return clamp(vec2(d1.z * d2.y - d1.y * d2.z, d1.x * d2.z - d1.z * d2.x) / det, vec2(-1.0e4), vec2(1.0e4));
}

// Bilinear 2x2 quad read of a sun cascade depth map (textureGather + linear weights) so close-up sun shadows
// interpolate smoothly across texel edges without Hermite mid-texel sharpening.
vec4 stSunQuad(sampler2D m, vec2 uv, vec2 res, vec3 c, vec2 g, float z_bias, float rp_max, out vec4 ref, out vec4 bw)
{
    vec2 t = uv * res - 0.5;
    vec2 b = clamp(floor(t), vec2(0.0), res - 2.0);
    vec2 f = clamp(t - b, vec2(0.0), vec2(1.0));
    bw = vec4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y));
    vec2 o = (b + 0.5) / res - c.xy;
    vec2 e = 1.0 / res;
    vec4 dx = o.x + vec4(0.0, e.x, e.x, 0.0);
    vec4 dy = o.y + vec4(e.y, e.y, 0.0, 0.0);
    ref = c.z - z_bias + clamp(g.x * dx + g.y * dy, -rp_max, 0.0);
    return textureGather(m, (b + 1.0) / res);
}

float stMarch(sampler2D m, vec2 res, vec4 s0, vec2 g, float z_bias, float rp_max, vec4 ds[ST_RAYS], float t_max, float floor_t, int steps, float jitter)
{
    vec3 c = s0.xyz / s0.w;
    float vis = 0.0;
    float inv_n1 = 1.0 / float(steps + 1);
    for (int k = 0; k < ST_RAYS; ++k)
    {
        float j = fract(jitter + 0.618034 * float(k));
        float blocked = 0.0;
        bool behind = false;
        float t_q = 0.0;
        vec3 q = c;
        vec3 dk = ds[k].xyz / s0.w; // orthographic sun cascade (ds[k].w == 0): avoid per-step divide
        for (int i = 0; i < steps && blocked < 0.999; ++i)
        {
            float un = i + 1 < steps ? (float(i + 1) + j) * inv_n1 : 1.0;
            float t_n = t_max * un * un;
            vec3 qn = c + t_n * dk;
            vec2 uv = c.xy + max(t_q, floor_t) * dk.xy;
            vec4 ref, bw;
            vec4 zs = stSunQuad(m, uv, res, c, g, z_bias, rp_max, ref, bw);
            float slack = 0.25 * (q.z - qn.z) + 1.0e-4;
            bvec4 cross_hit = bvec4(
                zs.x < ref.x && zs.x < q.z && zs.x > qn.z - slack,
                zs.y < ref.y && zs.y < q.z && zs.y > qn.z - slack,
                zs.z < ref.z && zs.z < q.z && zs.z > qn.z - slack,
                zs.w < ref.w && zs.w < q.z && zs.w > qn.z - slack);
            bvec4 under_hit = behind ? bvec4(
                zs.x < ref.x && zs.x > q.z,
                zs.y < ref.y && zs.y > q.z,
                zs.z < ref.z && zs.z > q.z,
                zs.w < ref.w && zs.w > q.z) : bvec4(false);
            vec4 hit = max(vec4(cross_hit), vec4(under_hit));
            blocked = max(blocked, dot(hit, bw));
            behind = behind || any(lessThan(zs, min(vec4(qn.z - slack), ref)));
            q = qn;
            t_q = t_n;
        }
        if (blocked < 0.999)
        {
            vec2 uv = c.xy + max(t_q, floor_t) * dk.xy;
            vec4 ref, bw;
            vec4 zs = stSunQuad(m, uv, res, c, g, z_bias, rp_max, ref, bw);
            bvec4 end_hit = bvec4(
                (zs.x < q.z || (behind && zs.x > q.z)) && zs.x < ref.x,
                (zs.y < q.z || (behind && zs.y > q.z)) && zs.y < ref.y,
                (zs.z < q.z || (behind && zs.z > q.z)) && zs.z < ref.z,
                (zs.w < q.z || (behind && zs.w > q.z)) && zs.w < ref.w);
            blocked = max(blocked, dot(vec4(end_hit), bw));
        }
        vis += 1.0 - blocked;
    }
    return vis / float(ST_RAYS);
}

// the 8 directions of a cascade, in the cascade's texture space: toward points of the light's disc
// (a Vogel spiral, rotated per pixel and frame; half_l is floored to at least ~1.25 texels over the march reach
// so tiny moonlight/sun discs filter smoothly across texel boundaries instead of exposing raw binary squares)
void stSunRays(mat4 m, vec3 L, float half_l, float theta, out vec4 ds[ST_RAYS])
{
    vec3 t1 = normalize(cross(L, abs(L.x) < 0.9 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0)));
    vec3 t2 = cross(L, t1);
    for (int k = 0; k < ST_RAYS; ++k)
    {
        float r = sqrt((float(k) + 0.5) / float(ST_RAYS));
        float phi = float(k) * ST_GOLDEN + theta;
        ds[k] = m * vec4(L + (half_l * r * cos(phi)) * t1 + (half_l * r * sin(phi)) * t2, 0.0);
    }
}

// the visibility through sun cascade j. spos: the receiver (view space), ng: its geometric normal
float stCascade(sampler2D map, int j, vec3 spos, vec3 ng, float sin_theta, vec3 L, vec2 nz)
{
    mat4 m = shadow_matrix[j];
    float texel_m = shadowTexelMetres(m, shadow_res);
    float s_z = shadowDepthScale(m);
    float z_bias = shadowWorldBias(texel_m, s_z, SHADOW_BIAS_TEXELS);
    float rp_max = shadowWorldBias(texel_m, s_z, SHADOW_PLANE_BIAS_MAX_TEXELS);
    float ndotl_g = dot(ng, L);
    float lit_g = smoothstep(-0.05, 0.25, ndotl_g);
    float term_g = smoothstep(-0.15, 0.05, ndotl_g) * (1.0 - lit_g);
    vec3 offset_pos = spos + ng * (SHADOW_NORMAL_OFFSET_TEXELS * texel_m * sin_theta * lit_g)
                           + L * (0.75 * texel_m * term_g);
    vec4 s0 = m * vec4(offset_pos, 1.0);
    vec2 grad = shadowPlaneGradient(m, ng) * smoothstep(0.05, 0.30, ndotl_g);
    // the reach of the march: 4, 8, 16 and 32 m, and no farther than a ray can wander from the
    // casters the cull guard keeps (the footprint) at the disc's angular radius
    float reach = j == 0 ? 4.0 : j == 1 ? 8.0 : j == 2 ? 16.0 : 32.0;
    float half_l = max(0.5 * shadow_light_size, 1.25 * texel_m / reach);
    float t_max = min(reach, SHADOW_FOOTPRINT_M / half_l);
    float floor_t = ST_SUN_KERNEL_MIN * texel_m / half_l;
    vec4 ds[ST_RAYS];
    stSunRays(m, L, half_l, 6.28318531 * nz.x, ds);
    int steps = clamp(int(ceil(t_max * half_l / texel_m)), 2, ST_STEPS_MAX);
    return stMarch(map, shadow_res, s0, grad, z_bias, rp_max, ds, t_max, floor_t, steps, nz.y);
}

float stCascadeVisibility(int j, vec3 spos, vec3 ng, float sin_theta, vec3 L, vec2 nz)
{
    if (j == 0) return stCascade(shadowMap0, 0, spos, ng, sin_theta, L, nz);
    if (j == 1) return stCascade(shadowMap1, 1, spos, ng, sin_theta, L, nz);
    if (j == 2) return stCascade(shadowMap2, 2, spos, ng, sin_theta, L, nz);
    return stCascade(shadowMap3, 3, spos, ng, sin_theta, L, nz);
}

float sampleDirectionalShadow(vec3 pos, vec3 norm, vec2 pos_screen)
{
    if (primary_shadow_strength <= 0.0)
    {
        return 1.0; // the dark gate or an invisible shadow: the final mix gives 1.0, so nothing to march
    }
    vec3 light_dir = normalize(primary_light_dir);
    float neg_d = -length(pos); // radial distance from eye: 100% invariant to camera orientation
    if (neg_d <= -shadow_clip.w)
    {
        return 1.0; // lit beyond the far split
    }
    float sin_theta;
    vec3 ng = shadowReceiverGeometry(pos_screen, pos, norm, light_dir, sin_theta);

    // the weights of the cascade blend (radial concentric shells); the pixel draws one cascade by them
    vec4 near_split = shadow_clip * -0.75;
    vec4 far_split = shadow_clip * -1.25;
    vec4 dom = near_split - far_split;
    float w[4];
    w[3] = neg_d < near_split.z ? 1.0 - max(neg_d - far_split.z, 0.0) / dom.z : 0.0;
    w[2] = (neg_d < near_split.y && neg_d > far_split.z) ? 1.0 - max(neg_d - far_split.y, 0.0) / dom.y - max(near_split.z - neg_d, 0.0) / dom.z : 0.0;
    w[1] = (neg_d < near_split.x && neg_d > far_split.y) ? 1.0 - max(neg_d - far_split.x, 0.0) / dom.x - max(near_split.y - neg_d, 0.0) / dom.y : 0.0;
    w[0] = neg_d > far_split.x ? 1.0 - max(near_split.x - neg_d, 0.0) / dom.x : 0.0;
    float total = max(w[0], 0.0) + max(w[1], 0.0) + max(w[2], 0.0) + max(w[3], 0.0);
    if (total <= 0.0)
    {
        return 1.0;
    }
    vec2 nz = stNoise();
    float pick = fract(nz.x * 7.0 + nz.y) * total;
    int j = 3;
    float acc = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        acc += max(w[i], 0.0);
        if (pick < acc)
        {
            j = i;
            break;
        }
    }
    float shadow = stCascadeVisibility(j, pos, ng, sin_theta, light_dir, nz);
    if (j == 3)
    {
        // the far fade of the last cascade: a term of the blend's sum, so its share of one draw is divided by the cascade's weight
        shadow += max((neg_d + shadow_clip.z) / (shadow_clip.z - shadow_clip.w) * 2.0 - 1.0, 0.0) / max(w[3], 1.0e-2);
    }
    return mix(1.0, clamp(shadow, 0.0, 1.0), primary_shadow_strength);
}

// <G1-BEGIN> (scripts/shadows/projector_pool_g1.py compiles everything from here to G1-END, with stubs for the rest)
// ---- projectors: a filtered lookup. A blocker search, then a percentage-closer filter whose radius follows the
// blockers' distance (PCSS, RTR4 7.6), on bilinear gathers of the light's tile at a fixed disc of offsets in the
// tile's own uv (no screen, frame or pixel term: the value of a receiver depends on its one tile, or its one cell of a wide lamp, alone).

uniform sampler2D proj_shadow_atlas;  // the pool's live atlas (D32F, depth as is: no compare, NEAREST, CLAMP_TO_EDGE)
uniform mat4 proj_shadow_matrix;      // view space -> this light's tile, [0,1]^3 (of the pose the tile was drawn with)
uniform vec4 proj_shadow_tile;        // atlas texel origin x, y; tile size N (texels); 1 / atlas size (a wide lamp: 0, 0, 0, 1 / atlas: its cells carry the rects)
uniform vec2 proj_shadow_light_size;  // metres: the emitter's extent across the beam, along the map's u and v axes: 1 cm times RenderShadowLightSize, whatever the prim
uniform vec3 proj_shadow_origin;      // view space: the projection centre of the pose the tile was drawn with, where the emitter is (the lamp's anchor)
uniform vec4 proj_shadow_grid;        // a wide lamp's cells: across u, across v (1 and 1: one tile, proj_shadow_tile), guard texels, unused
uniform vec4 proj_shadow_cells[16];   // per cell (index = row * 4 + column): atlas texel origin x, y, tile size Nc, interior Ni (Nc 0: not drawn)

// The tile of a wide lamp's cell that holds the lamp-image position uv (the lamp's matrix: [0,1]^2 over the whole image plane), and the
// position in it: the cell is floor(uv g); its interior of Ni texels spans 1 / g of the image, behind a guard of G texels, so
// uv_tile = ((uv g - cell) Ni + G) / Nc. gres: the virtual resolution of the lamp's texel grid (g Ni per axis, what one tile of the
// same texels would have), and tscale: d uv_tile / d uv, to bring the receiver plane's gradient into the tile. Returns false for a cell
// that has no drawn tile (Nc 0). Every tap of a receiver reads this one tile (the guard holds the neighbour's content past the seam).
bool stCellPick(vec2 uv, out vec4 tile, out vec2 uv_tile, out vec2 gres, out vec2 tscale)
{
    vec2 gr = proj_shadow_grid.xy;
    vec2 cell = clamp(floor(uv * gr), vec2(0.0), gr - 1.0);
    vec4 ct = proj_shadow_cells[int(cell.y) * 4 + int(cell.x)];
    tile = vec4(ct.xy, ct.z, proj_shadow_tile.w);
    float k = ct.w / max(ct.z, 1.0);
    uv_tile = (uv * gr - cell) * k + proj_shadow_grid.z / max(ct.z, 1.0);
    gres = gr * ct.w;
    tscale = gr * k;
    return ct.z > 0.0;
}

// What the filter needs of a projector, from its matrix (bias * glm::perspective * rigid view * rigid inv_view, the
// frustum symmetric; llprojectorshadows.cpp setupLight): with w = s.w the axial distance from the projector's centre, the
// map depth is z = c0 - c1 / w and uv moves k / w per metre across the axis. The near plane is at w = c1 / c0.
struct StSpot
{
    float c0;
    float c1;
    vec2 k;
};

StSpot stSpotSetup(mat4 m)
{
    vec3 r0 = vec3(m[0][0], m[1][0], m[2][0]);
    vec3 r1 = vec3(m[0][1], m[1][1], m[2][1]);
    vec4 r2 = vec4(m[0][2], m[1][2], m[2][2], m[3][2]);
    vec4 r3 = vec4(m[0][3], m[1][3], m[2][3], m[3][3]);
    StSpot sp;
    sp.c0 = dot(r2.xyz, r3.xyz) / dot(r3.xyz, r3.xyz); // s.z = c0 s.w - c1 for every point
    sp.c1 = sp.c0 * r3.w - r2.w;
    sp.k = vec2(length(r0 - 0.5 * r3.xyz), length(r1 - 0.5 * r3.xyz));
    return sp;
}

// Precomputed Vogel discs & Gaussian weights matching sqrt((k+0.5)/n) * (cos(k*ST_GOLDEN), sin(k*ST_GOLDEN))
// and exp(-2.0*(k+0.5)/32.0): eliminates 44 sqrt/cos/sin + 32 exp() per pixel per projector.
const vec2 ST_SPOT_SEARCH_DISC[12] = vec2[12](
    vec2(+0.2041241, +0.0000000), vec2(-0.2606993, +0.2388219), vec2(+0.0399042, -0.4546878), vec2(+0.3285945, +0.4285934),
    vec2(-0.6030114, -0.1066642), vec2(+0.5712250, -0.3633666), vec2(-0.1910636, +0.7107470), vec2(-0.3643790, -0.7015896),
    vec2(+0.7905567, +0.2887100), vec2(-0.8224425, +0.3394923), vec2(+0.3964716, -0.8472368), vec2(+0.2929824, +0.9340742)
);
const vec2 ST_SPOT_PCF_DISC[32] = vec2[32](
    vec2(+0.1250000, +0.0000000), vec2(-0.1596450, +0.1462479), vec2(+0.0244362, -0.2784383), vec2(+0.2012222, +0.2624588),
    vec2(-0.3692676, -0.0653182), vec2(+0.3498025, -0.2225157), vec2(-0.1170021, +0.4352419), vec2(-0.2231357, -0.4296341),
    vec2(+0.4841151, +0.1767981), vec2(-0.5036411, +0.2078957), vec2(+0.2427883, -0.5188245), vec2(+0.1794144, +0.5720013),
    vec2(-0.5407570, -0.3133797), vec2(+0.6343695, -0.1394644), vec2(-0.3871458, +0.5506751), vec2(-0.0894397, -0.6901996),
    vec2(+0.5490718, +0.4627583), vec2(-0.7388785, +0.0305549), vec2(+0.5389551, -0.5363323), vec2(-0.0360582, +0.7797915),
    vec2(-0.5128175, -0.6145268), vec2(+0.8123596, +0.1093018), vec2(-0.6883106, +0.4789086), vec2(+0.1880861, -0.8360614),
    vec2(+0.4350333, +0.7591911), vec2(-0.8504484, -0.2713162), vec2(+0.8261024, -0.3816803), vec2(-0.3578882, +0.8551556),
    vec2(-0.3194073, -0.8880338), vec2(+0.8499086, +0.4466882), vec2(-0.9440346, +0.2488445), vec2(+0.5365958, -0.8345298)
);
const float ST_SPOT_PCF_WEIGHT[32] = float[32](
    0.9692332, 0.9105104, 0.8553453, 0.8035226, 0.7548396, 0.7091062, 0.6661436, 0.6257840,
    0.5878697, 0.5522525, 0.5187932, 0.4873611, 0.4578334, 0.4300946, 0.4040365, 0.3795572,
    0.3565610, 0.3349580, 0.3146640, 0.2955994, 0.2776900, 0.2608656, 0.2450605, 0.2302131,
    0.2162652, 0.2031623, 0.1908533, 0.1792901, 0.1684275, 0.1582230, 0.1486367, 0.1396313
);
const float ST_SPOT_PCF_INV_WSUM = 0.07229412;

// a fixed Vogel disc of n points (unit radius, equal area each), the same orientation everywhere in the map
vec2 stSpotDisc(int k, int n)
{
    float r = sqrt((float(k) + 0.5) / float(n));
    float phi = float(k) * ST_GOLDEN;
    return r * vec2(cos(phi), sin(phi));
}

// The 2 x 2 texels of the tile whose bilinear footprint holds uv (tile-local), read with one gather at their shared
// corner in the atlas (so the hardware picks the four texels the weights assume, whatever its sub-texel precision; the
// atlas size is a power of two, so the corner is exact), in gather order (0,1) (1,1) (1,0) (0,0) from the quad's lower left
// texel. Returns the stored depths z, and in ref the receiver's reference at each texel's centre: its depth c.z less the
// constant bias, lowered (never raised) by the signed receiver plane g over the texel's offset, at most rp_max (S2's
// form). f: uv's bilinear fraction in the quad.
// edge (once per pixel): a tap of this pixel may leave the tile. The corner is then clamped into the tile and the
// components are selected again so that every texel index is clamped to the tile, as CLAMP_TO_EDGE does on a standalone
// map of the tile (bit for bit). The tile is taken as stored: a one-tile lamp has no guard texels; a cell's tile includes its guard, and a
// tap reaches the clamped edge only if the kernel plus one texel exceeds the guard.
vec4 stSpotQuadTile(vec4 tile, vec2 uv, vec3 c, vec2 g, float z_bias, float rp_max, bool edge, out vec4 ref, out vec2 f)
{
    float n = tile.z;
    vec2 res = vec2(n);
    vec2 t = uv * res - 0.5;
    vec2 b = floor(t);
    f = t - b;
    vec2 o = (b + 0.5) / res - c.xy;
    vec2 e = 1.0 / res;
    vec4 dx = o.x + vec4(0.0, e.x, e.x, 0.0);
    vec4 dy = o.y + vec4(e.y, e.y, 0.0, 0.0);
    ref = c.z - z_bias + clamp(g.x * dx + g.y * dy, -rp_max, 0.0);
    vec2 q = edge ? clamp(b, vec2(0.0), vec2(n - 2.0)) : b;
    vec4 z = textureGather(proj_shadow_atlas, (tile.xy + q + 1.0) * tile.w);
    if (edge)
    {
        z = b.x >= n - 1.0 ? z.yyzz : (b.x < 0.0 ? z.xxww : z); // the left column read past the right edge / the right one past the left
        z = b.y >= n - 1.0 ? z.xyyx : (b.y < 0.0 ? z.wzzw : z); // the lower row read past the top edge / the top one past the bottom
    }
    return z;
}

// the blocking test of one texel of the tile for receiver c: the depth at the texel clamped into the tile (CLAMP_TO_EDGE, as
// stSpotQuadTile), the reference at the texel's own (unclamped) centre, lowered by the receiver plane (stSpotQuadTile's rule)
bool stRvBlk(vec4 tile, ivec2 q, vec3 c, vec2 g, float z_bias, float rp_max)
{
    int n = int(tile.z);
    ivec2 qc = clamp(q, ivec2(0), ivec2(n - 1));
    float zs = texelFetch(proj_shadow_atlas, ivec2(tile.xy) + qc, 0).r;
    vec2 d = (vec2(q) + 0.5) / float(n) - c.xy;
    return zs < c.z - z_bias + clamp(dot(g, d), -rp_max, 0.0);
}

// the share of a uniform disc (the emitter's own shape: for a straight edge this is the exact penumbra of a disc light) on the
// side x > t of the line x = t, t in units of the disc's radius
float stRvSegment(float t)
{
    t = clamp(t, -1.0, 1.0);
    return (acos(t) - t * sqrt(max(1.0 - t * t, 0.0))) / ST_RV_PI;
}

// one texel of the edge frame (a along the edge, b across) around texel p
bool stRvB(vec4 tile, ivec2 p, bool sw, int a, int b, vec3 c, vec2 g, float z_bias, float rp_max)
{
    return stRvBlk(tile, p + (sw ? ivec2(b, a) : ivec2(a, b)), c, g, z_bias, rp_max);
}

int stRvLine(vec4 tile, ivec2 p, bool sw, float fb, float fa, vec3 c, vec2 g, float z_bias, float rp_max, out bool bh, out vec2 e0, out vec2 e1)
{
    bh = false;
    e0 = vec2(0.0);
    e1 = vec2(1.0, 0.0);
    int j0 = 99;
    int nb = 0;
    float best = 1.0e9;
    for (int j = -2; j <= 1; ++j)
    {
        bool lo = stRvB(tile, p, sw, 0, j, c, g, z_bias, rp_max);
        bool hi = stRvB(tile, p, sw, 0, j + 1, c, g, z_bias, rp_max);
        if (lo != hi)
        {
            ++nb;
            float dd = abs(fb - float(j + 1));
            if (dd < best) { best = dd; j0 = j; }
        }
    }
    if (nb != 1) return 0;
    bool bl = stRvB(tile, p, sw, 0, j0, c, g, z_bias, rp_max);
    bh = !bl;
    float b0 = float(j0 + 1);
    int dirc = 0;
    float ra_r[ST_RV_K], rh_r[ST_RV_K], ra_l[ST_RV_K], rh_l[ST_RV_K];
    int n_r = 0, n_l = 0;
    float kr = float(ST_RV_S + 1), kl = -float(ST_RV_S + 1), sr = 0.0, sl = 0.0;
    bool steep = false;
    for (int side = 0; side < 2; ++side)
    {
        int stp = side == 0 ? 1 : -1;
        int cur = j0;
        int nr = 0;
        bool first = true;
        for (int i = 1; i <= ST_RV_S; ++i)
        {
            int k = stp * i;
            bool a0 = stRvB(tile, p, sw, k, cur, c, g, z_bias, rp_max);
            bool a1 = stRvB(tile, p, sw, k, cur + 1, c, g, z_bias, rp_max);
            if (a0 == bl && a1 == bh) continue;
            int mv = 0;
            bool up2 = stRvB(tile, p, sw, k, cur + 2, c, g, z_bias, rp_max);
            bool dn1 = stRvB(tile, p, sw, k, cur - 1, c, g, z_bias, rp_max);
            if (a0 == bl && a1 == bl)
            {
                if (up2 == bh) mv = 1;
                else if (stRvB(tile, p, sw, k, cur + 3, c, g, z_bias, rp_max) == bh) mv = 2;
            }
            else if (a0 == bh && a1 == bh)
            {
                if (dn1 == bl) mv = -1;
                else if (stRvB(tile, p, sw, k, cur - 2, c, g, z_bias, rp_max) == bl) mv = -2;
            }
            if (mv == 0 && i <= 2 && ((a0 == bl && a1 == bl) || (a0 == bh && a1 == bh))) steep = true;
            int sg = mv > 0 ? 1 : (mv < 0 ? -1 : 0);
            if (first)
            {
                first = false;
                if (side == 0) { kr = float(k); sr = float(sg); } else { kl = float(k); sl = float(sg); }
            }
            int d = sg * stp;
            if (mv == 0 || (dirc != 0 && d != dirc)) break;
            dirc = d;
            if (i > ST_RV_D || nr >= ST_RV_K) break;
            float ra = side == 0 ? float(k) : float(k + 1);
            for (int m = 0; m < 2; ++m)
            {
                if (m >= abs(mv) || nr >= ST_RV_K) break;
                float rh = float(cur + 1 + sg * m) + 0.5 * float(sg);
                if (side == 0) { ra_r[nr] = ra; rh_r[nr] = rh; } else { ra_l[nr] = ra; rh_l[nr] = rh; }
                ++nr;
            }
            cur += mv;
        }
        if (side == 0) n_r = nr; else n_l = nr;
    }
    int nu = min(n_r, n_l);
    if (nu >= 1)
    {
        float sa = 0.0, sh = 0.0, saa = 0.0, sah = 0.0;
        for (int i = 0; i < ST_RV_K; ++i)
        {
            if (i >= nu) break;
            sa += ra_r[i] + ra_l[i];
            sh += rh_r[i] + rh_l[i];
            saa += ra_r[i] * ra_r[i] + ra_l[i] * ra_l[i];
            sah += ra_r[i] * rh_r[i] + ra_l[i] * rh_l[i];
        }
        float fn = float(2 * nu);
        float den = fn * saa - sa * sa;
        float beta = den > 1.0e-6 ? (fn * sah - sa * sh) / den : 0.0;
        float alpha = (sh - beta * sa) / fn;
        // Only revectorize genuine straight edges; curved silhouettes (avatars, limbs, heels) fall back to smooth PCF
        float max_err = 0.0;
        for (int i = 0; i < ST_RV_K; ++i)
        {
            if (i >= nu) break;
            max_err = max(max_err, abs(rh_r[i] - (alpha + beta * ra_r[i])));
            max_err = max(max_err, abs(rh_l[i] - (alpha + beta * ra_l[i])));
        }
        if (max_err > 0.65)
        {
            return 0;
        }
        e0 = vec2(-1.0, alpha - beta);
        e1 = vec2(1.0, alpha + beta);
        return 1;
    }
    // U-shapes (sl == sr != 0) and short runs (< 3 texels) are curved extrema or thin tips, not straight edges
    if (sl == sr && sl != 0.0)
    {
        return 0;
    }
    float al = kl + 1.0, ar = kr;
    if (ar - al < 3.0)
    {
        return 0;
    }
    e0 = vec2(al, b0 + 0.5 * sl);
    e1 = vec2(ar, b0 + 0.5 * sr);
    return steep ? 2 : 1;
}

float stRvVisibility(vec4 tile, vec3 c, vec2 g, float z_bias, float rp_max, vec2 rw, out bool ok)
{
    ok = true;
    float n = tile.z;
    vec2 t = c.xy * n;
    ivec2 p = ivec2(floor(t));
    vec2 f = t - vec2(p);
    uint bits = 0u;
    int ni = int(n);
    if (all(greaterThanEqual(p, ivec2(1))) && all(lessThanEqual(p, ivec2(ni - 3))))
    {
        for (int q = 0; q < 4; ++q)
        {
            ivec2 o = ivec2((q & 1) * 2 - 1, (q >> 1) * 2 - 1);
            vec4 z = textureGather(proj_shadow_atlas, (tile.xy + vec2(p + o) + 1.0) * tile.w);
            vec2 d0 = (vec2(p + o) + 0.5) / n - c.xy;
            vec4 dx = d0.x + vec4(0.0, 1.0, 1.0, 0.0) / n;
            vec4 dy = d0.y + vec4(1.0, 1.0, 0.0, 0.0) / n;
            vec4 ref = c.z - z_bias + clamp(g.x * dx + g.y * dy, -rp_max, 0.0);
            bvec4 b = lessThan(z, ref);
            int bx = o.x + 1, by = o.y + 1;
            if (b.w) bits |= 1u << uint(by * 4 + bx);
            if (b.z) bits |= 1u << uint(by * 4 + bx + 1);
            if (b.x) bits |= 1u << uint((by + 1) * 4 + bx);
            if (b.y) bits |= 1u << uint((by + 1) * 4 + bx + 1);
        }
    }
    else
    {
        for (int j = -1; j <= 2; ++j)
            for (int i = -1; i <= 2; ++i)
                if (stRvBlk(tile, p + ivec2(i, j), c, g, z_bias, rp_max)) bits |= 1u << uint((j + 1) * 4 + (i + 1));
    }
    if (bits == 0u || bits == 0xFFFFu)
    {
        if (max(rw.x, rw.y) > 1.0) ok = false;
        return bits == 0u ? 1.0 : 0.0;
    }
    int hx = 0, vy = 0;
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 3; ++i)
        {
            hx += int(((bits >> uint(j * 4 + i)) ^ (bits >> uint(j * 4 + i + 1))) & 1u);
            vy += int(((bits >> uint(i * 4 + j)) ^ (bits >> uint(i * 4 + j + 4))) & 1u);
        }
    bool sw = hx > vy;
    bool bh = false, bh2 = false;
    vec2 e0, e1, e0b, e1b;
    int r = stRvLine(tile, p, sw, sw ? f.x : f.y, sw ? f.y : f.x, c, g, z_bias, rp_max, bh, e0, e1);
    if (r != 1)
    {
        int r2 = stRvLine(tile, p, !sw, sw ? f.y : f.x, sw ? f.x : f.y, c, g, z_bias, rp_max, bh2, e0b, e1b);
        if (r2 == 1 || (r2 == 2 && r == 0))
        {
            sw = !sw;
            bh = bh2;
            e0 = e0b;
            e1 = e1b;
            r = 1;
        }
    }
    if (r == 0)
    {
        ok = false;
        return 1.0;
    }
    vec2 q0 = (sw ? e0.yx : e0) / rw;
    vec2 q1 = (sw ? e1.yx : e1) / rw;
    vec2 fq = f / rw;
    vec2 dir = normalize(q1 - q0);
    vec2 nrm = vec2(-dir.y, dir.x);
    vec2 up = sw ? vec2(1.0 / rw.x, 0.0) : vec2(0.0, 1.0 / rw.y);
    float side = dot(nrm, up) >= 0.0 ? 1.0 : -1.0;
    float dist = dot(fq - q0, nrm) * side;
    float lit = bh ? -dist : dist;
    return stRvSegment(-lit);
}

// Per-pixel rotation angle for the local-light Vogel discs (static per screen pixel: no temporal crawl, breaks up disc banding)
mat2 stSpotRot()
{
    float ang = fract(52.9829189 * fract(0.06711056 * gl_FragCoord.x + 0.00583715 * gl_FragCoord.y)) * 6.2831853;
    float ca = cos(ang);
    float sa = sin(ang);
    return mat2(ca, sa, -sa, ca);
}

// The percentage-closer filter at radius rf (texels per axis): ST_SPOT_TAPS rotated bilinear gathers on the Vogel disc,
// Gaussian-weighted over the disc so coarse texel staircases smooth out cleanly without wavy scallops.
float stSpotPCF(vec4 tile, vec3 c, vec2 g, float z_bias, float rp_max, vec2 rf, bool edge, mat2 rot)
{
    vec2 inv_res = rf / vec2(tile.z);
    float lit = 0.0;
    for (int k = 0; k < ST_SPOT_TAPS; ++k)
    {
        vec4 ref;
        vec2 f;
        vec2 ofs = rot * ST_SPOT_PCF_DISC[k];
        vec4 z = stSpotQuadTile(tile, c.xy + ofs * inv_res, c, g, z_bias, rp_max, edge, ref, f);
        vec4 bw = vec4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y));
        lit += ST_SPOT_PCF_WEIGHT[k] * dot(vec4(greaterThanEqual(z, ref)), bw);
    }
    return lit * ST_SPOT_PCF_INV_WSUM;
}

// The visibility of receiver c (tile uv and depth) through the light's tile. pen: the filter's radius in texels per
// unit of map depth between the receiver and its average blocker (x and y: the map's axes may differ in metres). kmax:
// the largest radius in texels, per axis, at least ST_SPOT_KERNEL_MIN (sampleProjectorShadow derives it in metres).
float stSpotFilterTile(vec4 tile, vec3 c, vec2 g, float z_bias, float z_tex, vec2 pen, vec2 kmax)
{
    vec2 res = vec2(tile.z);
    // the search: any blocker between the near plane (z = 0) and the receiver, in the disc its farthest one needs
    vec2 rs = clamp(pen * c.z, vec2(ST_SPOT_KERNEL_MIN), kmax);
    float rp_max = z_tex * max(SHADOW_PLANE_BIAS_MAX_TEXELS, ST_SPOT_PLANE_SLOPE * (max(rs.x, rs.y) + 1.0));
    // the filter's radius never exceeds the search's (the nearest blocker's depth is >= 0), so the search radius bounds every tap;
    // one texel of margin covers the rounding of uv * res per tap
    vec2 tc = c.xy * res - 0.5;
    float r = max(rs.x, rs.y);
    bool edge = any(lessThan(tc - r, vec2(1.0))) || any(greaterThan(tc + r, res - 2.0));
    mat2 rot = stSpotRot();
    float z_near = 0.0; // nearest blocker depth: contact hardening
    float n_blk = 0.0;
    vec2 inv_rs = rs / res;
    for (int k = 0; k < ST_SPOT_SEARCH; ++k)
    {
        vec4 ref;
        vec2 f;
        vec2 ofs = rot * ST_SPOT_SEARCH_DISC[k];
        vec4 z = stSpotQuadTile(tile, c.xy + ofs * inv_rs, c, g, z_bias, rp_max, edge, ref, f);
        vec4 blk = vec4(lessThan(z, ref));
        n_blk += blk.x + blk.y + blk.z + blk.w;
        vec4 bz = blk * z;
        z_near = max(z_near, max(max(bz.x, bz.y), max(bz.z, bz.w)));
    }
    if (n_blk == 0.0)
    {
        return 1.0; // nothing between the receiver and the light
    }
    if (n_blk == float(4 * ST_SPOT_SEARCH))
    {
        return 0.0; // the umbra: the filter's disc lies inside the search's
    }
    vec2 rphys = pen * max(c.z - z_near, 0.0);
    float rmax = max(rphys.x, rphys.y);
    vec2 rf = clamp(rphys, vec2(ST_SPOT_KERNEL_MIN), kmax);
    if (rmax >= ST_RV_HI)
    {
        return stSpotPCF(tile, c, g, z_bias, rp_max, rf, edge, rot);
    }
    float rp_rv = z_tex * max(SHADOW_PLANE_BIAS_MAX_TEXELS, ST_SPOT_PLANE_SLOPE * (max(max(rs.x, rs.y), ST_RV_HI) + 1.0));
    bool ok;
    float v = stRvVisibility(tile, c, g, z_bias, rp_rv, max(min(rphys, kmax), vec2(ST_RV_MIN)), ok);
    if (!ok)
    {
        return stSpotPCF(tile, c, g, z_bias, rp_max, rf, edge, rot);
    }
    if (rmax > ST_RV_LO)
    {
        v = mix(v, stSpotPCF(tile, c, g, z_bias, rp_max, rf, edge, rot), smoothstep(ST_RV_LO, ST_RV_HI, rmax));
    }
    return v;
}
// <G1-END>

// The visibility of this projector at the pixel (spotLightF.glsl, PROJECTOR_SHADOW_POOL). pos: view space; norm: the
// G-buffer normal; pos_screen: the pixel's screen uv. 1 outside the light's frustum and beyond the shadows' reach.
float sampleProjectorShadow(vec3 pos, vec3 norm, vec2 pos_screen)
{
    vec3 pos_px = pos; // the pixel's own position, for its geometric normal below
    // fades out with the camera distance, over the last 20 % of spot_shadow_reach
    float reach = spot_shadow_reach > 1.0 ? spot_shadow_reach : 128.0;
    float fade = clamp((reach - length(pos)) / (0.2 * reach), 0.0, 1.0);
    if (fade <= 0.0)
    {
        return 1.0;
    }
    mat4 m = proj_shadow_matrix;
    vec4 sr = m * vec4(pos, 1.0);
    if (sr.w <= 0.0)
    {
        return 1.0;
    }
    StSpot sp = stSpotSetup(m);
    // the map's texel grid: one tile (N per axis), or a wide lamp's cells (g Ni: the cell's interior, over the whole image)
    bool cells = proj_shadow_grid.x * proj_shadow_grid.y > 1.5;
    vec2 res = vec2(proj_shadow_tile.z);
    vec4 tile = proj_shadow_tile;
    vec2 uv_tile;
    vec2 tscale = vec2(1.0);
    if (cells && !stCellPick(sr.xy / sr.w, tile, uv_tile, res, tscale))
    {
        return 1.0; // the cell has no tile yet: lit without a shadow, as a lamp without a tile
    }
    // one texel of the map at the receiver, in metres (the map's coarser axis) and in map depth: the constant bias
    // (S2's SHADOW_BIAS_TEXELS) and the unit of the plane bias's cap; dz/dw = c1 / w^2 times the texel's width w / (k N)
    float kn = min(sp.k.x * res.x, sp.k.y * res.y);
    float texel_m = sr.w / kn;
    // the receiver plane: the geometric normal from the depth buffer (S2), not the normal-mapped one, from the pixel's
    // own position; and the sine of its angle to the projector's centre (the normal offset's scale)
    vec3 light_dir = normalize(proj_shadow_origin - pos_px);
    float sin_theta;
    vec3 ng = shadowReceiverGeometry(pos_screen, pos_px, norm, light_dir, sin_theta);
    // Smoothly transition from normal offset to a light-ward offset across grazing/back-facing triangles
    // (curved avatar terminators and back-facing thin shades) so there is no step discontinuity at dot(ng, L) == 0.
    float ndotl_g = dot(ng, light_dir);
    float lit_g = smoothstep(-0.05, 0.25, ndotl_g);
    pos = pos_px + ng * (SHADOW_NORMAL_OFFSET_TEXELS * texel_m * sin_theta * lit_g)
                 + light_dir * (max(1.5 * texel_m, 0.015) * (1.0 - lit_g));
    vec4 s0 = m * vec4(pos, 1.0);
    // outside the projector's frustum it lights nothing: no lookup
    if (s0.w <= 0.0 || any(greaterThan(abs(s0.xyz / s0.w - 0.5), vec3(0.5))))
    {
        return 1.0;
    }
    vec3 c = s0.xyz / s0.w;
    vec3 c_tile = c; // the receiver in the tile's own uv (the lamp's, for one tile)
    if (cells)
    {
        // the offset receiver may be in the neighbour cell: its own tile, size and texel
        if (!stCellPick(c.xy, tile, uv_tile, res, tscale))
        {
            return 1.0;
        }
        c_tile = vec3(uv_tile, c.z);
        kn = min(sp.k.x * res.x, sp.k.y * res.y);
    }
    float z_tex = sp.c1 / (kn * s0.w);
    // the emitter: a fixed 1 cm light times RenderShadowLightSize (proj_shadow_light_size, metres along the map's u and v),
    // centred on the projection centre, whatever the prim; the light's pose is the one the tile was drawn with, so
    // nothing here depends on the camera
    vec2 light = proj_shadow_light_size;
    // a blocker at depth zb gives a penumbra of radius light / 2 * (1 / wb - 1 / w) metres per unit of axial distance,
    // k * that in uv: 0.5 * light * k * (z - zb) / c1, here in texels per unit of z - zb
    vec2 pen = (0.5 / sp.c1) * light * sp.k * res;
    // the largest radius is a length at the receiver, not a count of texels: a texel of this tile is w / (k N) metres wide
    // there, so the cap in texels is ST_SPOT_RADIUS_MAX_M * k N / w. At least one texel (the filter's floor; the reconstruction draws an edge down to
    // ST_RV_MIN where the penumbra is narrower than ST_RV_HI), at most ST_SPOT_KERNEL_TEXELS_MAX (a wider disc is sampled coarser by the fixed taps)
    vec2 kmax = clamp(ST_SPOT_RADIUS_MAX_M * sp.k * res / s0.w, vec2(ST_SPOT_KERNEL_MIN), vec2(ST_SPOT_KERNEL_TEXELS_MAX));
    vec2 grad = (stSpotGradient(m, pos, ng, c) / tscale) * smoothstep(0.05, 0.30, ndotl_g);
    float shadow = stSpotFilterTile(tile, c_tile, grad, SHADOW_BIAS_TEXELS * z_tex, z_tex, pen, kmax);
    return mix(1.0, shadow, fade);
}

// The sun pass's b and a channels: unlit by the projectors (they shade themselves in spotLightF.glsl), so 1 exactly.
float sampleSpotShadow(vec3 pos, vec3 norm, int index, vec2 pos_screen)
{
    return 1.0;
}
