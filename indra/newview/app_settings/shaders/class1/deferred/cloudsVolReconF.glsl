/**
 * @file class1/deferred/cloudsVolReconF.glsl
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
 *
 * The volumetric clouds' temporal reconstruction (stage L7, doc/light/volumetric-clouds.md; the Aurora Viewer's
 * `recon`, clouds.wgsl): the half-resolution image from this frame's quarter of fresh pixels (cloudsVolTraceF.glsl)
 * and the last frame's image, reprojected for the camera's rotation and its horizontal move (the clouds are anchored
 * to the world; their drift and growth come through the clamp), clamped to the fresh pixels' 3x3 neighbourhood.
 */

/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

uniform sampler2D depthMap;          // the deferred depth: 1 where only the sky was drawn
uniform sampler2D cloud_vol_trace;   // this frame's trace (W/4 x H/4): rgb radiance, a transmittance
uniform sampler2D cloud_vol_tdepth;  // its distances (km)
uniform sampler2D cloud_vol_history; // the last frame's half-resolution image
uniform mat4 cv_inv_vp;              // clip -> world direction (rotation only, z up)
uniform mat4 cv_prev_vp;             // the last frame's rotation-only view-projection (world z up -> clip)
uniform vec4 cv_sizes;               // the full target's width and height, the half-resolution width and height
uniform vec4 cv_frame;               // x the frame, y 1 = the history is valid
uniform vec4 cv_delta;               // xyz the camera's move since the last frame (km, world z up), w 1 = reproject it

uvec2 cv_checker(uint frame)
{
    uint k = frame % 4u;
    return k == 0u ? uvec2(0u, 0u) : (k == 1u ? uvec2(1u, 1u) : (k == 2u ? uvec2(1u, 0u) : uvec2(0u, 1u)));
}

// Match the trace's odd-axis rounding. Four gathers cover the 4x4
// support of this half pixel in the full-resolution composite.
bool cv_near_sky(uvec2 hp)
{
    ivec2 base = ivec2(hp) * 2;
    base -= ivec2(greaterThanEqual(base, ivec2(cv_sizes.zw))) & (ivec2(cv_sizes.xy) & 1);
    vec2 last = max(cv_sizes.xy - 1.0, vec2(1.0));
    for (int dy = 0; dy <= 2; dy += 2)
    {
        for (int dx = 0; dx <= 2; dx += 2)
        {
            vec2 centre = clamp(vec2(base + ivec2(dx, dy)), vec2(1.0), last);
            if (any(greaterThanEqual(textureGather(depthMap, centre / cv_sizes.xy), vec4(1.0))))
            {
                return true;
            }
        }
    }
    return false;
}

// Physical transmission is in [0,1]. Negative marks a skipped sample.
// Keep hardware filtering in the interior. At a disocclusion use the
// current ray in place of each missing tap, including at a subpixel pan.
vec4 cv_history_tap(ivec2 p, vec4 fresh)
{
    vec4 h = texelFetch(cloud_vol_history, clamp(p, ivec2(0), ivec2(cv_sizes.zw) - 1), 0);
    return h.a < 0.0 ? fresh : h;
}

vec4 cv_history(vec2 uv, vec4 fresh)
{
    if (all(greaterThanEqual(textureGather(cloud_vol_history, uv, 3), vec4(0.0))))
    {
        return textureLod(cloud_vol_history, uv, 0.0);
    }
    vec2 p = uv * cv_sizes.zw - 0.5;
    ivec2 b = ivec2(floor(p));
    vec2 t = fract(p);
    vec4 a = mix(cv_history_tap(b, fresh), cv_history_tap(b + ivec2(1, 0), fresh), t.x);
    vec4 d = mix(cv_history_tap(b + ivec2(0, 1), fresh), cv_history_tap(b + ivec2(1), fresh), t.x);
    return mix(a, d, t.y);
}

void main()
{
    uvec2 hp = uvec2(gl_FragCoord.xy);
    if (!cv_near_sky(hp))
    {
        frag_color = vec4(0.0, 0.0, 0.0, -1.0);
        return;
    }
    ivec2 c = ivec2(hp / 2u);
    ivec2 ts = textureSize(cloud_vol_trace, 0) - 1;
    vec4 fresh = texelFetch(cloud_vol_trace, c, 0);
    vec4 mn = fresh;
    vec4 mx = fresh;
    for (int dy = -1; dy <= 1; ++dy)
    {
        for (int dx = -1; dx <= 1; ++dx)
        {
            if (dx == 0 && dy == 0) continue;
            vec4 s = texelFetch(cloud_vol_trace, clamp(c + ivec2(dx, dy), ivec2(0), ts), 0);
            if (s.a >= 0.0)
            {
                mn = min(mn, s);
                mx = max(mx, s);
            }
        }
    }
    float depth = texelFetch(cloud_vol_tdepth, c, 0).r;
    uint frame = uint(cv_frame.x);
    uvec2 chosen = min(uvec2(c) * 2u + cv_checker(frame), uvec2(cv_sizes.zw) - 1u);
    bool is_fresh = all(equal(hp, chosen));

    // the direction of this pixel (world, z up) and where its cloud was a frame ago
    vec2 ndc = (vec2(hp) + 0.5) / cv_sizes.zw * 2.0 - 1.0;
    vec4 w = cv_inv_vp * vec4(ndc, 1.0, 1.0);
    vec3 dir = normalize(w.xyz / w.w);
    vec3 pd = dir;
    if (cv_delta.w > 0.5)
    {
        pd = normalize(dir * depth + cv_delta.xyz);
    }
    vec4 clip = cv_prev_vp * vec4(pd, 1.0);
    vec2 puv = clip.xy / clip.w * 0.5 + 0.5;
    bool valid = cv_frame.y > 0.5 && clip.w > 0.0 && all(greaterThanEqual(puv, vec2(0.0))) && all(lessThanEqual(puv, vec2(1.0)));
    vec4 o = fresh;
    if (valid)
    {
        vec4 h = clamp(cv_history(puv, fresh), mn, mx);
        o = is_fresh ? mix(h, fresh, 0.25) : h;
    }
    frag_color = o;
}
