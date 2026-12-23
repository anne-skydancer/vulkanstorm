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
#define ST_SUN_KERNEL_MIN 1.0      // map texels: receiver-level Vogel-disc floor so close blockers and terminators filter smoothly without leaping past contact corners or thin walls
// the projectors' filtered lookup (sampleProjectorShadow)
#define ST_SPOT_RADIUS_MAX_M 0.045 // metres at the receiver: the largest radius of the search and of the filter
#define ST_SPOT_KERNEL_TEXELS_MAX 12.0 // texels: the same radius never exceeds this, so the fixed gathers keep covering the disc (kCellGuard in llprojectorshadowpool.h must stay >= this + 2: static_assert there)
#define ST_SPOT_SEARCH 12          // rotated gathers of the blocker search
#define ST_SPOT_TAPS 32            // rotated bilinear gathers of the filter (penumbra pixels only)
#define ST_SPOT_KERNEL_MIN 1.4     // map texels: diagonal Nyquist floor (~sqrt(2)) to eliminate sawtooth teeth on doorway edges without blurring contact
#define ST_SPOT_PLANE_SLOPE 8.0    // texels of depth per texel of offset the receiver plane may lower a tap's reference by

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
            bvec4 hit_b = bvec4(
                cross_hit.x || under_hit.x,
                cross_hit.y || under_hit.y,
                cross_hit.z || under_hit.z,
                cross_hit.w || under_hit.w);
            if (any(hit_b))
            {
                // When a farther blocker (wall/pillar) hits this step inside a 2x2 quad, neighbouring
                // texels in the same quad that are even closer to the light (e.g. a leaf occluding
                // that wall in the depth map) must also count as blocked so the overlap silhouette
                // never drops to partial visibility and leaves a 1-pixel bright outline.
                bvec4 closer_blk = lessThan(zs, min(vec4(q.z), ref));
                hit_b = bvec4(
                    hit_b.x || closer_blk.x,
                    hit_b.y || closer_blk.y,
                    hit_b.z || closer_blk.z,
                    hit_b.w || closer_blk.w);
            }
            blocked = max(blocked, dot(vec4(hit_b), bw));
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

#ifdef PROXY_LAMP
uniform usampler2DArray proxyMap_0;

float saturate_0(float x_0)
{
    return clamp(x_0, 0.0, 1.0);
}

vec4 proxyWeights_0(float t_0)
{
    float s_0 = 1.0 - t_0;
    return vec4(s_0 * s_0 * s_0, 4.0 - 6.0 * t_0 * t_0 + 3.0 * t_0 * t_0 * t_0, 4.0 - 6.0 * s_0 * s_0 + 3.0 * s_0 * s_0 * s_0, t_0 * t_0 * t_0) / 6.0;
}

float proxyQuad_0(uvec4 taps_0, vec2 wx_0, vec2 wy_0, float axial_0, float farZ_0)
{
    uvec4 p_0 = taps_0.wzxy;
    float _S1 = max(0.01200000010430813, farZ_0 / 4095.0);
    vec4 _S2 = vec4(_S1);
    vec4 _S3 = vec4(_S1 + 0.03500000014901161);
    return dot(vec4((p_0 >> 24) & 15U) * smoothstep(_S2, _S3, axial_0 - vec4(p_0 & 4095U) * (farZ_0 / 4095.0)) + vec4(p_0 >> 28) * smoothstep(_S2, _S3, axial_0 - vec4((p_0 >> 12) & 4095U) * (farZ_0 / 4095.0)), wx_0.xyxy * wy_0.xxyy) * 0.125;
}

float gentleOnset_0(float shadow_0)
{
    float t_1 = saturate_0(shadow_0 * 8.0);
    return shadow_0 * t_1 * (2.0 - t_1);
}

float proxyVisibility_0(vec2 pixel_0, int face_0, float axial_1, float farZ_1)
{
    vec2 base_0 = floor(pixel_0);
    vec4 x_1 = proxyWeights_0(pixel_0.x - base_0.x);
    vec4 y_0 = proxyWeights_0(pixel_0.y - base_0.y);
    float _S4 = float(face_0);
    uvec4 _S5 = (textureGather((proxyMap_0), (vec3(base_0 / 544.0, _S4)), (0)));
    vec2 _S6 = x_1.xy;
    vec2 _S7 = y_0.xy;
    float a_0 = proxyQuad_0(_S5, _S6, _S7, axial_1, farZ_1);
    uvec4 _S8 = (textureGather((proxyMap_0), (vec3((base_0 + vec2(2.0, 0.0)) / 544.0, _S4)), (0)));
    vec2 _S9 = x_1.zw;
    float b_0 = proxyQuad_0(_S8, _S9, _S7, axial_1, farZ_1);
    uvec4 _S10 = (textureGather((proxyMap_0), (vec3((base_0 + vec2(0.0, 2.0)) / 544.0, _S4)), (0)));
    vec2 _S11 = y_0.zw;
    float c_0 = proxyQuad_0(_S10, _S6, _S11, axial_1, farZ_1);
    uvec4 _S12 = (textureGather((proxyMap_0), (vec3((base_0 + 2.0) / 544.0, _S4)), (0)));
    return 1.0 - gentleOnset_0(saturate_0(a_0 + b_0 + c_0 + proxyQuad_0(_S12, _S9, _S11, axial_1, farZ_1)));
}


uniform ivec4 proxyBounds[6];
uniform float proxyFar;
float proxyLookup(vec2 pixel, int face, float axial)
{
    if (proxyFar <= 0.0) return 1.0;
    ivec4 bounds = proxyBounds[face];
    if (bounds.z == 0 || any(lessThan(pixel,vec2(bounds.xy))) ||
        any(greaterThanEqual(pixel,vec2(bounds.zw)))) return 1.0;
    return proxyVisibility_0(pixel, face, axial, proxyFar);
}

vec2 solidSlope_0(vec2 raw_0, float cosine_0)
{
    return raw_0 * smoothstep(0.0, 0.04500000178813934, cosine_0);
}

float solidLimit_0(vec2 slope_0, float radius_0, float width_0, float zTex_0, float original_0)
{
    return max(original_0, min(length(slope_0) / width_0, 24.0 * zTex_0) * (radius_0 + 1.41421401500701904));
}

#endif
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
    // the search: any blocker between the near plane (z = 0) and the receiver, widened slightly over the filter floor
    vec2 rs = clamp(max(pen * c.z, vec2(ST_SPOT_KERNEL_MIN + 1.0)), vec2(ST_SPOT_KERNEL_MIN), kmax);
#ifdef PROXY_LAMP
    float rp_max = solidLimit_0(g, max(rs.x, rs.y), tile.z, z_tex, z_tex * max(SHADOW_PLANE_BIAS_MAX_TEXELS, ST_SPOT_PLANE_SLOPE * (max(rs.x, rs.y) + 1.0)));
#else
    float rp_max = z_tex * max(SHADOW_PLANE_BIAS_MAX_TEXELS, ST_SPOT_PLANE_SLOPE * (max(rs.x, rs.y) + 1.0));
#endif
    // the filter's radius never exceeds the search's (the nearest blocker's depth is >= 0), so the search radius bounds every tap;
    // one texel of margin covers the rounding of uv * res per tap
    vec2 tc = c.xy * res - 0.5;
    float r = max(rs.x, rs.y);
    bool edge = any(lessThan(tc - r, vec2(1.0))) || any(greaterThan(tc + r, res - 2.0));
    mat2 rot = stSpotRot();
    // Evaluate the exact receiver center before the early-out shortcuts so small opaque casters
    // (1-3 shadow-map texels wide) and tiny openings in solid screens are never skipped by the outer ring.
    vec4 ref_c;
    vec2 f_c;
    vec4 z_c = stSpotQuadTile(tile, c.xy, c, g, z_bias, rp_max, edge, ref_c, f_c);
    vec4 bw_c = vec4((1.0 - f_c.x) * f_c.y, f_c.x * f_c.y, f_c.x * (1.0 - f_c.y), (1.0 - f_c.x) * (1.0 - f_c.y));
    vec4 blk_c = vec4(lessThan(z_c, ref_c));
    float w_c = dot(blk_c, bw_c);
    float z_sum = dot(blk_c * bw_c, z_c); // bilinearly weighted average blocker depth: smooth penumbra without 12-tap max scalloping
    float w_blk = w_c;
    float w_tot = 1.0;
    vec2 inv_rs = rs / res;
    for (int k = 0; k < ST_SPOT_SEARCH; ++k)
    {
        vec4 ref;
        vec2 f;
        vec2 ofs = rot * ST_SPOT_SEARCH_DISC[k];
        vec4 z = stSpotQuadTile(tile, c.xy + ofs * inv_rs, c, g, z_bias, rp_max, edge, ref, f);
        vec4 bw = vec4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y));
        vec4 blk = vec4(lessThan(z, ref));
        w_blk += dot(blk, bw);
        w_tot += 1.0;
        z_sum += dot(blk * bw, z);
    }
    if (w_blk <= 1.0e-4)
    {
        return 1.0; // nothing between the receiver and the light
    }
    if (w_blk >= w_tot - 1.0e-4)
    {
        return 0.0; // the umbra: the filter's disc lies inside the search's
    }
    float z_avg = z_sum / w_blk;
    // Prevent a farther-from-receiver blocker (e.g. a leaf closer to the light) in the outer search
    // disc from dragging z_avg down and exploding the PCF radius when the pixel is already occluded
    // by a closer-to-receiver blocker (pillar/wall), which otherwise leaks a 1-2 px bright outline.
    if (w_c > 0.25)
    {
        z_avg = max(z_avg, dot(blk_c * bw_c, z_c) / w_c);
    }
    vec2 rf = clamp(pen * max(c.z - z_avg, 0.0), vec2(ST_SPOT_KERNEL_MIN), kmax);
    return stSpotPCF(tile, c, g, z_bias, rp_max, rf, edge, rot);
}
// <G1-END>

uniform sampler2D proj_shadow_trans_atlas; // paired RGBA16 Beer-Lambert transmittance atlas (RGB trans, A min blocker depth)
uniform mat4 projection_matrix;            // eye space -> clip space (for screen-space contact shadows)
vec4 getPosition(vec2 pos_screen);

// 8-step screen-space depth-buffer contact shadow march over the first 5-14 cm toward the light:
// closes shadow-map bias gaps at heels, furniture legs, door frames, and folds (~0.2 ms GPU).
float stContactShadow(vec3 pos, vec3 norm, vec3 light_dir, float light_dist)
{
    float view_z = -pos.z;
    if (view_z <= 0.1 || view_z >= 18.0)
    {
        return 1.0;
    }
    float ndotl = dot(norm, light_dir);
    if (ndotl <= 0.20)
    {
        return 1.0;
    }
    float dist_fade = 1.0 - smoothstep(12.0, 18.0, view_z);
    float reach = min(min(0.14, 0.015 * view_z), light_dist * 0.5);
    if (reach <= 0.01)
    {
        return 1.0;
    }
    // Scale start offset and thickness window with view distance so grazing floors never
    // self-intersect quantized screen-space depth and produce diagonal IGN moire.
    vec3 start = pos + norm * max(0.012, 0.0035 * view_z);
    float min_thick = max(0.014, 0.0045 * view_z);
    float max_thick = max(0.070, 0.022 * view_z);
    float jitter = stIGN(gl_FragCoord.xy);
    float occ = 0.0;
    const float inv_steps = 1.0 / 8.0;
    for (int i = 0; i < 8; ++i)
    {
        float t = (float(i) + 0.25 + 0.5 * jitter) * inv_steps;
        vec3 p = start + light_dir * (reach * t);
        vec4 clip = projection_matrix * vec4(p, 1.0);
        if (clip.w <= 0.0)
        {
            break;
        }
        vec2 uv = (clip.xy / clip.w) * 0.5 + 0.5;
        if (any(lessThan(uv, vec2(0.002))) || any(greaterThan(uv, vec2(0.998))))
        {
            break;
        }
        float scene_z = getPosition(uv).z;
        // View space looks down -Z: closer surface has larger (less negative) z
        float depth_diff = scene_z - p.z;
        if (depth_diff > min_thick && depth_diff < max_thick)
        {
            float hit = smoothstep(min_thick, min_thick * 2.0, depth_diff) * (1.0 - smoothstep(max_thick * 0.6, max_thick, depth_diff));
            occ = max(occ, hit);
            if (occ > 0.99)
            {
                break;
            }
        }
    }
    return 1.0 - occ * dist_fade * smoothstep(0.20, 0.45, ndotl) * 0.85;
}

// Depth-aware bilinear Beer-Lambert transmittance lookup inside a projector tile:
// tests each of the 2x2 texels' exact un-interpolated depth (t.a) individually BEFORE bilinear blending
// so GL_LINEAR never averages blocker depth with 1.0 (eliminating white silhouette halos), and uses
// slope-scaled bias so curved sheer garments never self-shadow in stripes.
vec3 stSampleTransTile(vec4 tile, vec2 uv_tile, float z_recv, vec2 grad, float z_bias)
{
    int n = int(tile.z);
    vec2 t = uv_tile * tile.z - 0.5;
    ivec2 b = ivec2(floor(t));
    vec2 f = clamp(t - vec2(b), vec2(0.0), vec2(1.0));
    ivec2 orig = ivec2(tile.xy);
    ivec2 hi = ivec2(n - 1);
    float slope_bias = (abs(grad.x) + abs(grad.y)) / max(tile.z, 1.0);
    float tb = max(z_bias * 3.0, slope_bias * 1.5 + z_bias * 2.0);

    vec4 t00 = texelFetch(proj_shadow_trans_atlas, orig + clamp(b,               ivec2(0), hi), 0);
    vec4 t10 = texelFetch(proj_shadow_trans_atlas, orig + clamp(b + ivec2(1, 0), ivec2(0), hi), 0);
    vec4 t01 = texelFetch(proj_shadow_trans_atlas, orig + clamp(b + ivec2(0, 1), ivec2(0), hi), 0);
    vec4 t11 = texelFetch(proj_shadow_trans_atlas, orig + clamp(b + ivec2(1, 1), ivec2(0), hi), 0);

    vec3 c00 = mix(vec3(1.0), t00.rgb, smoothstep(t00.a + tb * 0.5, t00.a + tb * 1.5, z_recv));
    vec3 c10 = mix(vec3(1.0), t10.rgb, smoothstep(t10.a + tb * 0.5, t10.a + tb * 1.5, z_recv));
    vec3 c01 = mix(vec3(1.0), t01.rgb, smoothstep(t01.a + tb * 0.5, t01.a + tb * 1.5, z_recv));
    vec3 c11 = mix(vec3(1.0), t11.rgb, smoothstep(t11.a + tb * 0.5, t11.a + tb * 1.5, z_recv));

    return mix(mix(c00, c10, f.x), mix(c01, c11, f.x), f.y);
}

// Pick dominant cube face (0=-Z, 1=+X, 2=-X, 3=+Y, 4=-Y, 5=+Z) and project local position lp into that face's (rx, ry, rz)
int stCubeFacePick(vec3 lp, out vec3 fp)
{
    vec3 a = abs(lp);
    if (a.z >= a.x && a.z >= a.y)
    {
        if (lp.z <= 0.0)
        {
            fp = vec3(lp.x, lp.y, -lp.z);
            return 0;
        }
        fp = vec3(-lp.x, lp.y, lp.z);
        return 5;
    }
    if (a.x >= a.y)
    {
        if (lp.x >= 0.0)
        {
            fp = vec3(lp.z, lp.y, lp.x);
            return 1;
        }
        fp = vec3(-lp.z, lp.y, -lp.x);
        return 2;
    }
    if (lp.y >= 0.0)
    {
        fp = vec3(lp.x, lp.z, lp.y);
        return 3;
    }
    fp = vec3(lp.x, -lp.z, -lp.y);
    return 4;
}

// Project a local-space normal nl into the chosen cube face's (right, up, look) basis
vec3 stCubeFaceNormal(vec3 nl, int face)
{
    if (face == 0) return vec3(nl.x, nl.y, -nl.z);
    if (face == 1) return vec3(nl.z, nl.y, nl.x);
    if (face == 2) return vec3(-nl.z, nl.y, -nl.x);
    if (face == 3) return vec3(nl.x, nl.z, nl.y);
    if (face == 4) return vec3(nl.x, -nl.z, -nl.y);
    return vec3(-nl.x, nl.y, nl.z);
}

// Cube-face wide-projector shadow + transmittance lookup (proj_shadow_grid.x < 0)
vec3 sampleProjectorCubeShadowRGB(vec3 pos_px, vec3 norm, vec2 pos_screen, float fade, bool has_trans)
{
    float near_d = proj_shadow_grid.y;
    float far_d = proj_shadow_grid.z;
    vec3 lp0 = (proj_shadow_matrix * vec4(pos_px, 1.0)).xyz;
    vec3 fp0;
    int face0 = stCubeFacePick(lp0, fp0);
    if (fp0.z <= near_d || fp0.z >= far_d)
    {
        return vec3(1.0);
    }
    vec4 ct0 = proj_shadow_cells[face0];
    if (ct0.z <= 0.0)
    {
        return vec3(1.0);
    }
    float texel_m = (2.0 * fp0.z) / max(ct0.w, 1.0);
    vec3 light_dir = normalize(proj_shadow_origin - pos_px);
    float sin_theta;
    vec3 ng = shadowReceiverGeometry(pos_screen, pos_px, norm, light_dir, sin_theta);
    float ndotl_g = dot(ng, light_dir);
    float lit_g = smoothstep(-0.05, 0.25, ndotl_g);
    float term_g = smoothstep(-0.15, 0.05, ndotl_g) * (1.0 - lit_g);
    vec3 pos = pos_px + ng * (clamp(SHADOW_NORMAL_OFFSET_TEXELS * texel_m, 0.008, 0.025) * sin_theta * lit_g)
                      + light_dir * (clamp(0.75 * texel_m, 0.008, 0.02) * term_g);

    vec3 lp = (proj_shadow_matrix * vec4(pos, 1.0)).xyz;
    vec3 fp;
    int face = stCubeFacePick(lp, fp);
    if (fp.z <= near_d || fp.z >= far_d)
    {
        return vec3(1.0);
    }
    vec4 ct = proj_shadow_cells[face];
    if (ct.z <= 0.0)
    {
        return vec3(1.0);
    }
    vec4 tile = vec4(ct.xy, ct.z, proj_shadow_tile.w);
    float nc = ct.z;
    float ni = max(ct.w, 1.0);
    vec2 u_ndc = fp.xy / fp.z;
    vec2 uv_tile = 0.5 + 0.5 * u_ndc * (ni / nc);
    float c1 = (near_d * far_d) / max(far_d - near_d, 1.0e-4);
    float z_face = (far_d * (fp.z - near_d)) / (max(far_d - near_d, 1.0e-4) * fp.z);

    // Analytical receiver-plane gradient in tile UV space
    vec3 nl = mat3(proj_shadow_matrix) * ng;
    vec3 nf = stCubeFaceNormal(nl, face);
    float denom = nf.x * u_ndc.x + nf.y * u_ndc.y + nf.z;
#ifdef PROXY_LAMP
    vec2 grad = vec2(0.0), planeSlope = vec2(0.0);
#else
    vec2 grad = vec2(0.0);
#endif
    if (abs(denom) > 1.0e-4)
    {
#ifdef PROXY_LAMP
        planeSlope = clamp(vec2(-nf.x, -nf.y) * (2.0 * c1 * nc / (ni * fp.z * denom)), vec2(-1.0e4), vec2(1.0e4)); grad = planeSlope
#else
        grad = clamp(vec2(-nf.x, -nf.y) * (2.0 * c1 * nc / (ni * fp.z * denom)), vec2(-1.0e4), vec2(1.0e4))
#endif
             * smoothstep(0.05, 0.30, ndotl_g);
    }

    float kn = 0.5 * ni;
    float z_tex = c1 / (kn * fp.z);
    vec2 pen = (0.5 / c1) * proj_shadow_light_size * vec2(kn);
    vec2 kmax = clamp(ST_SPOT_RADIUS_MAX_M * vec2(kn) / fp.z, vec2(ST_SPOT_KERNEL_MIN), vec2(ST_SPOT_KERNEL_TEXELS_MAX));
    float z_bias = SHADOW_BIAS_TEXELS * z_tex;
#ifdef PROXY_LAMP
    float sh = stSpotFilterTile(tile, vec3(uv_tile, z_face), solidSlope_0(planeSlope, ndotl_g), z_bias, z_tex, pen, kmax);
    sh *= proxyLookup(271.5 + 256.0 * u_ndc, face, fp.z);
if (sh > 0.05)
#else
    float sh = stSpotFilterTile(tile, vec3(uv_tile, z_face), grad, z_bias, z_tex, pen, kmax);
    if (sh > 0.05)
#endif
    {
        sh *= stContactShadow(pos_px, ng, light_dir, length(proj_shadow_origin - pos_px));
    }
    vec3 trans = has_trans ? stSampleTransTile(tile, uv_tile, z_face, grad, z_bias) : vec3(1.0);
    return mix(vec3(1.0), trans * sh, fade);
}

// The RGB visibility (opaque shadow * Beer-Lambert transmittance) of this projector at the pixel (spotLightF.glsl, PROJECTOR_SHADOW_POOL).
vec3 sampleProjectorShadowRGB(vec3 pos, vec3 norm, vec2 pos_screen)
{
    vec3 pos_px = pos; // the pixel's own position, for its geometric normal below
    // fades out with the camera distance, over the last 20 % of spot_shadow_reach
    float reach = spot_shadow_reach > 1.0 ? spot_shadow_reach : 128.0;
    float fade = clamp((reach - length(pos)) / (0.2 * reach), 0.0, 1.0);
    if (fade <= 0.0)
    {
        return vec3(1.0);
    }
    if (proj_shadow_grid.x < 0.0)
    {
        return sampleProjectorCubeShadowRGB(pos_px, norm, pos_screen, fade, proj_shadow_grid.x < -1.5);
    }
    bool has_trans = proj_shadow_grid.w > 0.5;
    mat4 m = proj_shadow_matrix;
    vec4 sr = m * vec4(pos, 1.0);
    if (sr.w <= 0.0)
    {
        return vec3(1.0);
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
        return vec3(1.0); // the cell has no tile yet: lit without a shadow, as a lamp without a tile
    }
    // one texel of the map at the receiver, in metres (the map's coarser axis) and in map depth
    float kn = min(sp.k.x * res.x, sp.k.y * res.y);
    float texel_m = sr.w / kn;
    vec3 light_dir = normalize(proj_shadow_origin - pos_px);
    float sin_theta;
    vec3 ng = shadowReceiverGeometry(pos_screen, pos_px, norm, light_dir, sin_theta);
    float ndotl_g = dot(ng, light_dir);
    float lit_g = smoothstep(-0.05, 0.25, ndotl_g);
    float term_g = smoothstep(-0.15, 0.05, ndotl_g) * (1.0 - lit_g);
    pos = pos_px + ng * (clamp(SHADOW_NORMAL_OFFSET_TEXELS * texel_m, 0.008, 0.025) * sin_theta * lit_g)
                 + light_dir * (clamp(0.75 * texel_m, 0.008, 0.02) * term_g);
    vec4 s0 = m * vec4(pos, 1.0);
    if (s0.w <= 0.0 || any(greaterThan(abs(s0.xyz / s0.w - 0.5), vec3(0.5))))
    {
        return vec3(1.0);
    }
    vec3 c = s0.xyz / s0.w;
    vec3 c_tile = c;
    if (cells)
    {
        if (!stCellPick(c.xy, tile, uv_tile, res, tscale))
        {
            return vec3(1.0);
        }
        c_tile = vec3(uv_tile, c.z);
        kn = min(sp.k.x * res.x, sp.k.y * res.y);
    }
    float z_tex = sp.c1 / (kn * s0.w);
    vec2 light = proj_shadow_light_size;
    vec2 pen = (0.5 / sp.c1) * light * sp.k * res;
    vec2 kmax = clamp(ST_SPOT_RADIUS_MAX_M * sp.k * res / s0.w, vec2(ST_SPOT_KERNEL_MIN), vec2(ST_SPOT_KERNEL_TEXELS_MAX));
#ifdef PROXY_LAMP
    vec2 planeSlope = (stSpotGradient(m, pos, ng, c) / tscale); vec2 grad = planeSlope * smoothstep(0.05, 0.30, ndotl_g);
#else
    vec2 grad = (stSpotGradient(m, pos, ng, c) / tscale) * smoothstep(0.05, 0.30, ndotl_g);
#endif
    float z_bias = SHADOW_BIAS_TEXELS * z_tex;
#ifdef PROXY_LAMP
    float shadow = stSpotFilterTile(tile, c_tile, solidSlope_0(planeSlope, ndotl_g), z_bias, z_tex, pen, kmax);
    shadow *= proxyLookup(15.5 + 512.0 * c.xy, 0, s0.w);
if (shadow > 0.05)
#else
    float shadow = stSpotFilterTile(tile, c_tile, grad, z_bias, z_tex, pen, kmax);
    if (shadow > 0.05)
#endif
    {
        shadow *= stContactShadow(pos_px, ng, light_dir, length(proj_shadow_origin - pos_px));
    }
    vec3 trans = has_trans ? stSampleTransTile(tile, c_tile.xy, c_tile.z, grad, z_bias) : vec3(1.0);
    return mix(vec3(1.0), trans * shadow, fade);
}

float sampleProjectorShadow(vec3 pos, vec3 norm, vec2 pos_screen)
{
    return dot(sampleProjectorShadowRGB(pos, norm, pos_screen), vec3(0.2126, 0.7152, 0.0722));
}

// The sun pass's b and a channels: unlit by the projectors (they shade themselves in spotLightF.glsl), so 1 exactly.
float sampleSpotShadow(vec3 pos, vec3 norm, int index, vec2 pos_screen)
{
    return 1.0;
}
