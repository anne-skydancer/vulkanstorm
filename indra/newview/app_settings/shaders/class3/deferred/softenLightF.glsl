/**
 * @file class3/deferred/softenLightF.glsl
 *
 * $LicenseInfo:firstyear=2007&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2007, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

/*[EXTRA_CODE_HERE]*/

#define FLT_MAX 3.402823466e+38

out vec4 frag_color;

const float M_PI = 3.14159265;

#if defined(HAS_SUN_SHADOW) || defined(HAS_SSAO)
uniform sampler2D lightMap;
#endif

uniform sampler2D     lightFunc;

uniform float blur_size;
uniform float blur_fidelity;

#if defined(HAS_SSAO)
uniform float ssao_irradiance_scale;
uniform float ssao_irradiance_max;
#endif

// Inputs
uniform vec4 clipPlane;
uniform mat3 env_mat;
uniform mat3  ssao_effect_mat;
uniform vec3 primary_light_dir; // <Vulkanstorm/> L3: eye space, unit
uniform int classic_mode;

in vec2 vary_fragcoord;

uniform mat4 inv_proj;
uniform vec2 screen_res;

vec4 getNorm(vec2 pos_screen);
vec4 getPositionWithDepth(vec2 pos_screen, float depth);

void calcAtmosphericVarsLinear(vec3 inPositionEye, vec3 norm, vec3 light_dir, out vec3 sunlit, out vec3 amblit, out vec3 atten, out vec3 additive);
vec3  atmosFragLightingLinear(vec3 l, vec3 additive, vec3 atten);
vec3  scaleSoftClipFragLinear(vec3 l);

// reflection probe interface
void sampleReflectionProbes(inout vec3 ambenv, inout vec3 glossenv,
    vec2 tc, vec3 pos, vec3 norm, float glossiness, bool transparent, vec3 amblit_linear);
void sampleReflectionProbesLegacy(inout vec3 ambenv, inout vec3 glossenv, inout vec3 legacyenv,
        vec2 tc, vec3 pos, vec3 norm, float glossiness, float envIntensity, bool transparent, vec3 amblit_linear);
void applyGlossEnv(inout vec3 color, vec3 glossenv, vec4 spec, vec3 pos, vec3 norm);
void applyLegacyEnv(inout vec3 color, vec3 legacyenv, vec4 spec, vec3 pos, vec3 norm, float envIntensity);
float getDepth(vec2 pos_screen);

vec3 linear_to_srgb(vec3 c);
vec3 srgb_to_linear(vec3 c);
float sunShadowedDiffuse(float da, float shadow);

uniform vec4 waterPlane;

uniform int cube_snapshot;

uniform float sky_hdr_scale;

// <Vulkanstorm> stage AT2-2: physical sky + EEP filter tables, probes, stars, and HDR-off tone curve
uniform sampler2D at_trans_lut;     // 256 x 64 clear-day transmittance T
uniform sampler2D at_filter_a;      // 1 x 108 EEP filter table A
uniform sampler2D at_filter_b;      // 1 x 108 EEP filter table B
uniform sampler2D at_cast_light;    // 1 x 1 (irr_p_eff, irr_w, k_eff, defined)
uniform int       at_sky_active;    // 1 when AT2-2 tables are built
uniform int       at_sky_mode;      // 0 main view, 1 probe radiance, 2 probe irradiance
uniform int       at_desaturate_irr;// 1 when RenderDesaturateIrradiance is enabled
uniform int       at_hdr_off;       // 1 when RenderHDREnabled is false (D5 = c)
uniform mat3      at_view_to_world; // eye space -> region space (z up)
uniform vec3      at_sun_glow_norm; // dome frame (y up)
uniform vec3      at_glow;          // EEP glow.x, glow.y, glow.z
uniform float     at_sun_moon_blend;
uniform float     at_sky_hdr_scale; // main-view sky_hdr_scale kept by LLAtmosphereLUTs
uniform vec4      at_tonemap_params;// x exposure, y tonemap_mix, z tonemap_type (0 PBRNeutral, 1 ACES), w unused

vec3 at_night_sky(vec3 d, vec3 dx, vec3 dy, float pixel, vec3 background);

// Ground-observer transmittance T(0, mu) from the 256 x 64 clear-day table (exact match to pa_trans_uv at h = 0)
vec3 at_trans_ground(float mu)
{
    const float rg = 6360.0;
    const float rt = 6420.0;
    const float top = 60.0;
    const float hh = sqrt(top * (rt + rg));
    float disc = top * (rt + rg) + rg * rg * mu * mu;
    float d = max(0.0, -rg * mu + sqrt(max(disc, 0.0)));
    float u = clamp((d - top) / max(hh - top, 1e-6), 0.0, 1.0);
    vec2 sz = vec2(textureSize(at_trans_lut, 0));
    vec2 uv = (vec2(u, 0.0) * (sz - 1.0) + 0.5) / sz;
    return texture(at_trans_lut, uv).rgb;
}

// Smooth night handover of cast-light scale from physical k by day to today's 1.0 at night (LLSkyFilter::effective_cast_scale)
float at_cast_scale()
{
    vec4 cl = texelFetch(at_cast_light, ivec2(0, 0), 0);
    if (cl.w < 0.5)
    {
        return 1.0;
    }
    float w = smoothstep(1e-4, 2e-2, cl.z);
    return mix(1.0, cl.z, w);
}

// Lookup A and B at elevation of dome-frame direction d (y up) using Hillaire's latitude mapping (llskyfilter.h)
vec3 at_eval_sky(vec3 dome_dir, out vec3 sky_vis)
{
    float el = asin(clamp(dome_dir.y, -1.0, 1.0));
    float v = 0.5 + 0.5 * (el < 0.0 ? -1.0 : 1.0) * sqrt(abs(el) / (0.5 * M_PI));
    float h = float(textureSize(at_filter_a, 0).y);
    float vt = (v * (h - 1.0) + 0.5) / h;
    vec3 A = texture(at_filter_a, vec2(0.5, vt)).rgb;
    vec3 B = texture(at_filter_b, vec2(0.5, vt)).rgb;
    // Analytic near-sun glow (exact match to skyV.glsl / sf_haze_glow)
    float g = max(1.0 - dot(dome_dir, at_sun_glow_norm), 0.001) * at_glow.x;
    float haze_glow = (1.0 - at_sun_moon_blend) * (pow(g, at_glow.z) + 0.25);
#if defined(HAS_EMISSIVE)
    // With RenderHDREnabled off, deferredScreen's emissive attachment is 8-bit GL_RGB, clamping to [0, 1] before srgb_to_linear.
    float c_max = at_hdr_off > 0 ? 1.0 : 5.0;
    vec3 c = clamp((A + B * haze_glow) * 2.0, vec3(0.0), vec3(c_max));
#else
    // Without HAS_EMISSIVE, skyF wrote into 8-bit GL_RGBA (frag_data[0]) for the main view, clamping to [0, 1] before srgb_to_linear.
    // Reflection probe captures (at_sky_mode != 0) evaluate in float and must match skyFilterF::sf_look's clamp of 5.0.
    float c_max = at_sky_mode == 0 ? 1.0 : 5.0;
    vec3 c = clamp((A + B * haze_glow) * 2.0, vec3(0.0), vec3(c_max));
#endif
    sky_vis = srgb_to_linear(c) * at_sky_hdr_scale;
    if (at_sky_mode == 0)
    {
        return sky_vis;
    }
    // Reflection probe captures: physical cast-light level with creator's tint (k_eff x W, smooth night handover)
    vec3 cast_col = sky_vis * at_cast_scale();
    if (at_sky_mode == 2 && at_desaturate_irr > 0)
    {
        float lum = dot(cast_col, vec3(0.2126, 0.7152, 0.0722));
        cast_col = vec3(lum);
    }
    return cast_col;
}

// HDR-off (D5 = c): Khronos PBR Neutral & ACES Hill tone curves + triangular IGN dither for 8-bit write
vec3 at_tonemap_pbr_neutral(vec3 col)
{
    const float startCompression = 0.76;
    const float desaturation = 0.15;
    float x = min(col.r, min(col.g, col.b));
    float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    col -= offset;
    float peak = max(col.r, max(col.g, col.b));
    if (peak < startCompression) return col;
    const float d = 1.0 - startCompression;
    float newPeak = 1.0 - d * d / (peak + d - startCompression);
    col *= newPeak / peak;
    float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    return mix(col, vec3(newPeak), g);
}

vec3 at_tonemap_aces(vec3 col)
{
    const mat3 inp = mat3(0.59719, 0.07600, 0.02840,
                          0.35458, 0.90834, 0.13383,
                          0.04823, 0.01566, 0.83777);
    const mat3 outp = mat3( 1.60475, -0.10208, -0.00327,
                           -0.53108,  1.10813, -0.07276,
                           -0.07367, -0.00605,  1.07602);
    col = inp * col;
    vec3 a = col * (col + 0.0245786) - 0.000090537;
    vec3 b = col * (0.983729 * col + 0.4329510) + 0.238081;
    return clamp(outp * (a / b), 0.0, 1.0);
}

float at_ign(vec2 p)
{
    return fract(52.9829189 * fract(0.06711056 * p.x + 0.00583715 * p.y));
}

vec3 at_hdr_off_encode(vec3 linear_col)
{
    vec3 exposed = max(linear_col, vec3(0.0)) * at_tonemap_params.x;
    vec3 mapped = at_tonemap_params.z > 0.5 ? at_tonemap_aces(exposed) : at_tonemap_pbr_neutral(exposed);
    vec3 out_col = clamp(mix(exposed, mapped, at_tonemap_params.y), 0.0, 1.0);
    float dither = (at_ign(gl_FragCoord.xy) + at_ign(gl_FragCoord.xy + vec2(5.588238, 13.719))) - 1.0;
    return clamp(out_col + dither / 255.0, 0.0, 1.0);
}
// </Vulkanstorm>

// <Vulkanstorm> Tinted translucent shadows (stained glass & sheer fabrics, Stochastic cascades 0-1)
uniform sampler2D shadowTransMap0;
uniform sampler2D shadowTransMap1;
uniform int       shadow_trans_active;
uniform mat4      shadow_trans_mat0;
uniform mat4      shadow_trans_mat1;
uniform vec2      shadow_trans_clip;
uniform float     primary_shadow_strength;

vec3 sampleShadowTransCascade(sampler2D map, mat4 mat, vec3 pos)
{
    vec4 stc = mat * vec4(pos, 1.0);
    if (stc.w <= 0.0)
    {
        return vec3(1.0);
    }
    vec3 c = stc.xyz / stc.w;
    if (any(lessThan(c.xy, vec2(0.0))) || any(greaterThan(c.xy, vec2(1.0))) || c.z <= 0.0 || c.z >= 1.0)
    {
        return vec3(1.0);
    }
    // Depth-aware bilinear Beer-Lambert transmittance lookup: test each of the 2x2 texels'
    // exact un-interpolated depth (t.a) individually BEFORE bilinear blending so GL_LINEAR
    // never averages blocker depth with 1.0 (eliminating bright silhouette halos on leaves).
    ivec2 sz = textureSize(map, 0);
    vec2 t = c.xy * vec2(sz) - 0.5;
    ivec2 b = ivec2(floor(t));
    vec2 f = clamp(t - vec2(b), vec2(0.0), vec2(1.0));
    ivec2 hi = sz - ivec2(1);

    vec4 t00 = texelFetch(map, clamp(b,               ivec2(0), hi), 0);
    vec4 t10 = texelFetch(map, clamp(b + ivec2(1, 0), ivec2(0), hi), 0);
    vec4 t01 = texelFetch(map, clamp(b + ivec2(0, 1), ivec2(0), hi), 0);
    vec4 t11 = texelFetch(map, clamp(b + ivec2(1, 1), ivec2(0), hi), 0);

    vec3 c00 = mix(vec3(1.0), t00.rgb, smoothstep(t00.a + 0.0003, t00.a + 0.0012, c.z));
    vec3 c10 = mix(vec3(1.0), t10.rgb, smoothstep(t10.a + 0.0003, t10.a + 0.0012, c.z));
    vec3 c01 = mix(vec3(1.0), t01.rgb, smoothstep(t01.a + 0.0003, t01.a + 0.0012, c.z));
    vec3 c11 = mix(vec3(1.0), t11.rgb, smoothstep(t11.a + 0.0003, t11.a + 0.0012, c.z));

    return mix(mix(c00, c10, f.x), mix(c01, c11, f.x), f.y);
}

vec3 sampleShadowTransmittance(vec3 pos)
{
    float d = length(pos);
    float c0_near = shadow_trans_clip.x * 0.75;
    float c0_far  = shadow_trans_clip.x * 1.15;
    float c1_near = shadow_trans_clip.y * 0.80;
    float c1_far  = shadow_trans_clip.y * 1.15;
    if (d >= c1_far)
    {
        return vec3(1.0);
    }
    if (d <= c0_near)
    {
        return sampleShadowTransCascade(shadowTransMap0, shadow_trans_mat0, pos);
    }
    if (d < c0_far)
    {
        vec3 t0 = sampleShadowTransCascade(shadowTransMap0, shadow_trans_mat0, pos);
        vec3 t1 = sampleShadowTransCascade(shadowTransMap1, shadow_trans_mat1, pos);
        return mix(t0, t1, smoothstep(c0_near, c0_far, d));
    }
    vec3 t1 = sampleShadowTransCascade(shadowTransMap1, shadow_trans_mat1, pos);
    return mix(t1, vec3(1.0), smoothstep(c1_near, c1_far, d));
}
// </Vulkanstorm>

void calcHalfVectors(vec3 lv, vec3 n, vec3 v, out vec3 h, out vec3 l, out float nh, out float nl, out float nv, out float vh, out float lightDist);
void calcDiffuseSpecular(vec3 baseColor, float metallic, inout vec3 diffuseColor, inout vec3 specularColor);

vec3 pbrBaseLight(vec3 diffuseColor,
                  vec3 specularColor,
                  float metallic,
                  vec3 pos,
                  vec3 norm,
                  float perceptualRoughness,
                  vec3 light_dir,
                  vec3 sunlit,
                  float scol,
                  vec3 radiance,
                  vec3 irradiance,
                  vec3 colorEmissive,
                  float ao,
                  vec3 additive,
                  vec3 atten);

GBufferInfo getGBuffer(vec2 screenpos);
vec3 clampHDRRange(vec3 color);

void adjustIrradiance(inout vec3 irradiance, float ambocc)
{
    // use sky settings ambient or irradiance map sample, whichever is brighter
    //irradiance = max(amblit_linear, irradiance);

#if defined(HAS_SSAO)
    irradiance = mix(ssao_effect_mat * min(irradiance.rgb*ssao_irradiance_scale, vec3(ssao_irradiance_max)), irradiance.rgb, ambocc);
#endif
}

void main()
{
    vec2  tc           = vary_fragcoord.xy;
    float depth        = getDepth(tc.xy);
    vec4  pos          = getPositionWithDepth(tc, depth);

    GBufferInfo gb = getGBuffer(tc);

    vec3 colorEmissive = gb.emissive.rgb;
    float envIntensity = gb.envIntensity;
    vec3  light_dir   = primary_light_dir; // <Vulkanstorm/> L3: the primary light

    vec4 baseColor     = gb.albedo;
    vec4 spec        = gb.specular; // NOTE: PBR linear Emissive

    // <Vulkanstorm> stage AT2-2: depth-independent sky ray & screen derivatives outside branches
    vec4 sky_view_p = inv_proj * vec4(tc * 2.0 - 1.0, 1.0, 1.0);
    vec3 sky_world_dir = normalize(at_view_to_world * (sky_view_p.xyz / sky_view_p.w));
    vec3 sky_dx = dFdx(sky_world_dir);
    vec3 sky_dy = dFdy(sky_world_dir);
    float sky_pixel = max(max(length(sky_dx), length(sky_dy)), 1e-6);
    bool is_at2_sky = false;
    // </Vulkanstorm>

#if defined(HAS_SUN_SHADOW) || defined(HAS_SSAO)
    vec2 scol_ambocc = texture(lightMap, vary_fragcoord.xy).rg;
#endif

#if defined(HAS_SUN_SHADOW)
    float scol       = max(scol_ambocc.r, baseColor.a);
#else
    float scol = 1.0;
#endif
#if defined(HAS_SSAO)
    float ambocc     = scol_ambocc.g;
#else
    float ambocc = 1.0;
#endif

    vec3  color = vec3(0);
    float bloom = 0.0;

    vec3 sunlit;
    vec3 amblit;
    vec3 additive;
    vec3 atten;

    calcAtmosphericVarsLinear(pos.xyz, gb.normal, light_dir, sunlit, amblit, additive, atten);

    if (classic_mode > 0)
        sunlit *= 1.35;

    vec3 sunlit_linear = sunlit;
    vec3 amblit_linear = amblit;

    // <Vulkanstorm> Tinted translucent shadows (stained glass & sheer fabrics)
    if (shadow_trans_active > 0 && scol > 0.001 && primary_shadow_strength > 0.001)
    {
        sunlit_linear *= mix(vec3(1.0), sampleShadowTransmittance(pos.xyz), clamp(primary_shadow_strength, 0.0, 1.0));
    }
    // </Vulkanstorm>

    vec3  radiance  = vec3(0);

    if (GET_GBUFFER_FLAG(gb.gbufferFlag, GBUFFER_FLAG_HAS_PBR))
    {
        vec3 orm = spec.rgb;
        float perceptualRoughness = orm.g;
        float metallic = orm.b;
        float ao = orm.r;

        vec3  irradiance = amblit_linear;

        // PBR IBL
        float gloss      = 1.0 - perceptualRoughness;

        sampleReflectionProbes(irradiance, radiance, tc, pos.xyz, gb.normal, gloss, false, amblit_linear);

        adjustIrradiance(irradiance, ambocc);

        vec3 diffuseColor;
        vec3 specularColor;
        calcDiffuseSpecular(baseColor.rgb, metallic, diffuseColor, specularColor);

        vec3 v = -normalize(pos.xyz);
        color = pbrBaseLight(diffuseColor, specularColor, metallic, v, gb.normal, perceptualRoughness, light_dir, sunlit_linear, scol, radiance, irradiance, colorEmissive, ao, additive, atten);
    }
    else if (GET_GBUFFER_FLAG(gb.gbufferFlag, GBUFFER_FLAG_HAS_HDRI))
    {
        // actual HDRI sky, just copy color value
        color = colorEmissive.rgb;
    }
    else if (GET_GBUFFER_FLAG(gb.gbufferFlag, GBUFFER_FLAG_SKIP_ATMOS))
    {
        //should only be true of WL sky, port over base color value and scale for fake HDR
#if defined(HAS_EMISSIVE)
        vec3 fg_raw = colorEmissive.rgb;
#else
        vec3 fg_raw = baseColor.rgb;
#endif
        // <Vulkanstorm> stage AT2-2: evaluate physical/filtered sky and real night sky in float,
        // composited behind sun/moon/clouds using the coverage alpha in baseColor.a.
        if (at_sky_active > 0)
        {
            is_at2_sky = true;
            vec3 dome_dir = normalize(vec3(sky_world_dir.y, sky_world_dir.z, sky_world_dir.x));
            vec3 sky_vis;
            vec3 sky_linear = at_eval_sky(dome_dir, sky_vis);
            vec3 stars_linear = at_sky_mode == 0 ? at_night_sky(sky_world_dir, sky_dx, sky_dy, sky_pixel, sky_vis) : vec3(0.0);
            float cov = clamp(baseColor.a, 0.0, 1.0);
            float fg_scale = at_sky_mode == 0 ? at_sky_hdr_scale : at_sky_hdr_scale * at_cast_scale();
            // Zero-coverage optical/additive effects (skyF halo/rainbow and legacy starsF) travel in spec.rgb (scaled by 0.5)
            // so translucent clouds never divide them by cloud coverage.
            vec3 optic_linear = srgb_to_linear(spec.rgb * 2.0) * fg_scale;
            vec3 fg_linear = cov > 1e-4
                ? srgb_to_linear(fg_raw / cov) * cov * fg_scale
                : vec3(0.0);
            float cls_inv = classic_mode > 0 ? (1.0 / 1.1) : 1.0;
            color = (sky_linear + optic_linear + stars_linear * cls_inv) * (1.0 - cov) + fg_linear;
        }
        else
        {
            color = srgb_to_linear(fg_raw) * sky_hdr_scale;
        }
        // </Vulkanstorm>
    }
    else
    {
        // legacy shaders are still writng sRGB to gbuffer
        baseColor.rgb = srgb_to_linear(baseColor.rgb);

        spec.rgb = srgb_to_linear(spec.rgb);

        float da          = clamp(dot(gb.normal, light_dir.xyz), 0.0, 1.0);

        vec3 irradiance = amblit;
        vec3 glossenv = vec3(0);
        vec3 legacyenv = vec3(0);

        sampleReflectionProbesLegacy(irradiance, glossenv, legacyenv, tc, pos.xyz, gb.normal, spec.a, envIntensity, false, amblit_linear);

        adjustIrradiance(irradiance, ambocc);

        // apply lambertian IBL only (see pbrIbl)
        color.rgb = irradiance;

        if (classic_mode > 0)
        {
            da = pow(da,1.2);
            vec3 sun_contrib = vec3(sunShadowedDiffuse(da, scol));

            color.rgb = srgb_to_linear(color.rgb * 0.9 + (linear_to_srgb(sun_contrib) * sunlit_linear * 0.7));
            sunlit_linear = srgb_to_linear(sunlit_linear);
        }
        else
        {
            vec3 sun_contrib = sunShadowedDiffuse(da, scol) * sunlit_linear;
            color.rgb += sun_contrib;
        }

        color.rgb *= baseColor.rgb;

        vec3 refnormpersp = reflect(pos.xyz, gb.normal);

        if (spec.a > 0.0)
        {
            vec3  lv = light_dir.xyz;
            vec3  h, l, v = -normalize(pos.xyz);
            float nh, nl, nv, vh, lightDist;
            vec3 n = gb.normal;
            calcHalfVectors(lv, n, v, h, l, nh, nl, nv, vh, lightDist);

            if (nl > 0.0 && nh > 0.0)
            {
                float lit = min(nl*6.0, 1.0);

                float sa = nh;
                float fres = pow(1 - vh, 5) * 0.4+0.5;
                float gtdenom = 2 * nh;
                float gt = max(0,(min(gtdenom * nv / vh, gtdenom * nl / vh)));

                scol *= fres*texture(lightFunc, vec2(nh, spec.a)).r*gt/(nh*nl);
                color.rgb += lit*scol*sunlit_linear.rgb*spec.rgb;
            }

            // add radiance map
            applyGlossEnv(color, glossenv, spec, pos.xyz, gb.normal);

        }

        color.rgb = mix(color.rgb, baseColor.rgb, baseColor.a);

        if (envIntensity > 0.0)
        {  // add environment map
            applyLegacyEnv(color, legacyenv, spec, pos.xyz, gb.normal, envIntensity);
        }
   }

    //color.r = classic_mode > 0 ? 1.0 : 0.0;
    float final_scale = 1;
    if (classic_mode > 0)
        final_scale = 1.1;

    vec3 out_linear = color.rgb * final_scale;
    // <Vulkanstorm> stage AT2-2 (D5 = c): with RenderHDREnabled off, apply exposure + tone curve + dither before 8-bit write
    if (is_at2_sky && at_hdr_off > 0)
    {
        frag_color.rgb = at_hdr_off_encode(out_linear);
    }
    else
    {
        frag_color.rgb = clampHDRRange(out_linear); //output linear since local lights will be added to this shader's results
    }
    // </Vulkanstorm>
    frag_color.a = 0.0;
}
