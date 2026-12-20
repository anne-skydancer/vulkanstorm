// SPDX-License-Identifier: GPL-3.0-or-later
// Geometry and projection conventions shared with LLProjectorShadows.
// Recheck the face after bias, before reading either the fixed or posed layer.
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

// Point and wide projector faces share the same 90 degree projection.
float sampleLampCube(vec3 pos_px, vec3 norm, vec2 pos_screen, float fade)
{
    float near_d = proj_shadow_grid.y;
    float far_d = proj_shadow_grid.z;
    vec3 lp0 = (proj_shadow_matrix * vec4(pos_px, 1.0)).xyz;
    vec3 fp0;
    int face0 = stCubeFacePick(lp0, fp0);
    if (fp0.z <= near_d || fp0.z >= far_d)
    {
        return 1.0;
    }
    vec4 ct0 = proj_shadow_cells[face0];
    if (ct0.z <= 0.0)
    {
        return 1.0;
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
        return 1.0;
    }
    vec4 ct = proj_shadow_cells[face];
    if (ct.z <= 0.0)
    {
        return 1.0;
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
    vec2 grad = vec2(0.0);
    if (abs(denom) > 1.0e-4)
    {
        grad = clamp(vec2(-nf.x, -nf.y) * (2.0 * c1 * nc / (ni * fp.z * denom)), vec2(-1.0e4), vec2(1.0e4));
        grad = solidSlope_0(grad, ndotl_g);
    }

    float kn = 0.5 * ni;
    float z_tex = c1 / (kn * fp.z);
    vec2 pen = (0.5 / c1) * proj_shadow_light_size * vec2(kn);
    vec2 kmax = clamp(ST_SPOT_RADIUS_MAX_M * vec2(kn) / fp.z, vec2(ST_SPOT_KERNEL_MIN), vec2(ST_SPOT_KERNEL_TEXELS_MAX));
    float z_bias = SHADOW_BIAS_TEXELS * z_tex;
    float sh = stSpotFilterTile(tile, vec3(uv_tile, z_face), grad, z_bias, z_tex, pen, kmax);
    sh *= proxyLookup(271.5 + 256.0 * u_ndc, face, fp.z);
    return mix(1.0, sh, fade);
}
