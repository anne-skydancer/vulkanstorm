/**
 * @file class1/deferred/cloudsVolFuncsF.glsl
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
 *
 * Volumetric cloud modeling, lighting, and ray-marching (Nubis 2/3 dimensional profiles + Hillaire 2016
 * energy-conserving integration + Wrenninge 4-octave multi-scattering + Jendersie/d'Eon 2023 Mie phase).
 * Linked into cloudsVolTraceF.glsl (live + still photo) and cloudShadowVolF.glsl (volumetric cloud shadow map).
 *
 * Frame: kilometres, y up, x east, z north, the camera at the origin; cv_light in the same frame.
 * Light inputs and haze match the flat layer's terms (cloudsV.glsl, softenLightF.glsl) so every EEP sky
 * preserves its creator look and tone.
 */

uniform sampler3D cloud_vol_base;    // 128^3 RGBA8: R Perlin-Worley, G B A Worley FBMs (TileableVolumeNoise, MIT)
uniform sampler3D cloud_vol_erosion; // 32^3 RGBA8: R G B Worley FBMs
uniform sampler2D cloud_vol_curl;    // 128^2 RGBA8: RG the curl * 0.5 + 0.5
uniform sampler2D cloud_vol_weather; // weather map (cloudsVolWeatherF.glsl): R primary, G middle, B high, A detail

// Cloud bands (llcloudscape.h), sorted by height; cv_map.w of them are present
uniform vec4 cv_layer[3];  // x base km, y top km, z profile (0 sheet .. 1 heap), w cover gain
uniform vec4 cv_shape[3];  // x extinction km^-1 at density 1, y erosion, z anvil, w base noise tile (km)
uniform vec4 cv_place[3];  // xy weather map offset (km), z sheet, w weather channel
uniform vec4 cv_noise[3];  // xy noise frame offset (km), z fibre stretch along wind, w far (km)
uniform vec4 cv_march[3];  // x steps, y light steps, z step count cap, w base noise cross-fade to half tile
uniform vec4 cv_map;       // x weather map period (km), yz wind direction (east, north; unit), w band count
uniform vec4 cv_light;     // xyz clouds' light (y up, unit)
uniform vec4 cv_gain;      // x sun gain, y sky light gain, z convective billow offset (km)

// Sky uniforms (cloudsV.glsl)
uniform vec3 sunlight_color;
uniform vec3 ambient_color;
uniform vec3 blue_horizon;
uniform vec3 blue_density;
uniform float haze_horizon;
uniform float haze_density;
uniform float cloud_shadow;
uniform float density_multiplier;
uniform float max_y;
uniform vec3 glow;
uniform vec3 cloud_color;
uniform vec3 cloud_light_transmittance; // AT1: sun transmittance at cloud layer (linear)
uniform float cloud_moon_blend;         // L3: 0 sun, 1 moon/night
uniform float sky_hdr_scale;
uniform int classic_mode;               // legacy pre-7.0 sky (llsettingsvo.cpp)

vec3 srgb_to_linear(vec3 c);
vec3 linear_to_srgb_unclamped(vec3 c);

const float CV_PI = 3.14159265;
const float CV_R_PLANET = 6371.0;
const float CV_BASE_Y = 2.1;        // base noise vertical aspect
const float CV_EROSION_MACRO = 0.5; // medium cauliflower lobe tile (km; exact divisor of WRAP_KM = 1680)
const float CV_EROSION_FINE  = 0.25;// fine rim & underside wisp tile (km; exact divisor of WRAP_KM = 1680)
const float CV_CURL_KM = 3.0;       // curl noise tile (km)
const float CV_STEP_WARP = 1.6;
const float CV_STEP_MAX_KM = 0.3;
const float CV_DENSITY_MIN = 0.002;
const float CV_CLASSIC_SCALE = 1.1; // softenLightF.glsl classic-mode scale (LLCloudscape::CLASSIC_SCALE)
const float CV_LIGHT_Y_MIN = 0.05;  // lowest light elevation for inter-band taps (~2.9 deg)

float cv_final_scale()
{
    return sky_hdr_scale * (classic_mode > 0 ? CV_CLASSIC_SCALE : 1.0);
}

float cv_remap(float v, float lo, float hi, float nlo, float nhi)
{
    return nlo + (v - lo) * (nhi - nlo) / max(hi - lo, 1e-6);
}

float cv_height(vec3 p)
{
    return length(p + vec3(0.0, CV_R_PLANET, 0.0)) - CV_R_PLANET;
}

// Nubis 2/3 rounded dome height profile:
// - Small isolated puffs (low cover) cap their vertical height so they stay plump instead of becoming vertical needles.
// - Cumulus domes have a softly rounded condensation base and a bulbous upper dome (tapering from 0.45..1.0, never a pointy cone).
// - Cumulonimbus (anvil -> 1) builds a full-height column into its upper anvil.
float cv_height_grad(float hf, float t, float top, float anvil, float cover)
{
    float puff_cap = mix(0.34, 1.0, smoothstep(0.04, 0.52, cover));
    float heap_top = clamp(puff_cap * mix(0.62, 1.0, top), 0.28, 1.0);
    float top_end = mix(mix(1.0, heap_top, t), 1.0, anvil);
    float base_ramp = smoothstep(0.0, mix(0.22, 0.14, t), hf);
    float top_start = mix(mix(0.65, 0.45, t), 0.82, anvil) * top_end;
    float top_fall = 1.0 - smoothstep(top_start, top_end, hf);
    return base_ramp * top_fall;
}

// Noise-frame position of point p in band b (world east/north, or wind-aligned stretched frame for cirrus fibres).
vec3 cv_noise_pos(vec3 p, float h, int b)
{
    vec2 q = p.xz;
    float stretch = cv_noise[b].z;
    if (stretch > 1.0)
    {
        vec2 w = cv_map.yz;
        q = vec2(dot(q, w) / stretch, q.y * w.x - q.x * w.y);
    }
    q += cv_noise[b].xy;
    return vec3(q.x, h, q.y);
}

// Base 128^3 Perlin-Worley + Worley FBM noise, cross-faded to half tile during etage transitions.
vec4 cv_base_noise(vec3 q, int b)
{
    vec3 uvw = vec3(q.x, q.y * CV_BASE_Y, q.z) / cv_shape[b].w;
    vec4 n = textureLod(cloud_vol_base, uvw, 0.0);
    float f = cv_march[b].w;
    if (f > 0.0)
    {
        n = mix(n, textureLod(cloud_vol_base, uvw * 2.0, 0.0), f);
    }
    return n;
}

// Density of band b at p (0..1); `full` evaluates two-octave cauliflower erosion and curl-sheared wisps.
// `ng` returns the macro Worley FBM value for underside / sheet sculptural shading.
float cv_density_g(vec3 p, int b, bool full, out float ng)
{
    ng = 0.0;
    vec4 L = cv_layer[b];
    float h = cv_height(p);
    float hf = (h - L.x) / (L.y - L.x);
    if (hf <= 0.0 || hf >= 1.0)
    {
        return 0.0;
    }
    vec4 w = textureLod(cloud_vol_weather, (p.xz + cv_place[b].xy) / cv_map.x, 0.0);
    int ch = int(cv_place[b].w);
    float cover = w[ch] * L.w;
    if (cover < 0.01)
    {
        return 0.0;
    }

    float t = L.z;
    float sheet = cv_place[b].z;
    float anvil = cv_shape[b].z;
    vec3 q = cv_noise_pos(p, h, b);
    vec4 n = cv_base_noise(q, b);
    ng = n.g;

    // Macro Perlin-Worley cloud lobes (full [0, 1] dynamic range so clear sky gaps stay open)
    float low_fbm = n.g * 0.625 + n.b * 0.25 + n.a * 0.125;
    float macro = clamp(cv_remap(n.r, (1.0 - low_fbm) * 0.45, 1.0, 0.0, 1.0), 0.0, 1.0);

    // Undulating base and top so grazing rays never hit flat horizontal planes
    float thick = mix(mix(0.30, 1.0, clamp(n.g * 1.5, 0.0, 1.0)), 1.0, t);
    float lift = 0.14 * t;
    float hv = clamp((hf - lift * clamp(n.b * 1.5 - 0.2, 0.0, 1.0)) / (1.0 - lift), 0.0, 1.0);

    // 3D dimensional profile: parabolic dome spread + aspect-coupled rounded height profile
    float h_grad = cv_height_grad(hv / thick, t, ch == 0 ? w.a : 0.5, anvil, cover);
    float spread = mix(1.0, mix(1.0, 0.72, hf * hf), t) + anvil * smoothstep(0.72, 0.92, hf) * 0.95;
    // Respect the creator's weather map & Cloud Coverage slider; only close gaps into a sheet on truly overcast skies
    float sheet_fill = smoothstep(0.45, 1.0, sheet);
    float cov = clamp(mix(cover * 0.85 * spread, max(cover, 0.85), sheet_fill), 0.0, 1.0);

    float shaped = macro * h_grad * mix(mix(0.48, 1.0, clamp(n.g * 1.8, 0.0, 1.0)), 1.0, t);
    float dp = clamp(cv_remap(shaped, 1.0 - cov, 1.0, 0.0, 1.0), 0.0, 1.0);
    // Suppress stray sub-pixel specks on isolated heaps
    dp *= mix(smoothstep(0.03, 0.22, dp), 1.0, sheet) * mix(0.55, 1.0, cov);

    if (!full || dp <= 0.0)
    {
        return dp;
    }

    // Two-octave Worley cauliflower erosion + curl-sheared wispy bases & cirrus filaments
    bool is_cirrus = cv_noise[b].z > 1.0;
    float billow = cv_gain.z * L.z;
    vec2 curl = textureLod(cloud_vol_curl, (q.xz + vec2(billow * 0.4, -billow * 0.25)) / CV_CURL_KM, 0.0).xy * 2.0 - 1.0;
    float curl_amp = is_cirrus ? 0.45 : 0.20 * (1.0 - 0.65 * hf);
    vec3 qd = q + vec3(curl.x, 0.0, curl.y) * curl_amp - vec3(0.0, billow * 0.55, 0.0);

    vec4 e1 = textureLod(cloud_vol_erosion, qd / CV_EROSION_MACRO, 0.0);
    vec4 e2 = textureLod(cloud_vol_erosion, (qd + vec3(0.17, 0.31, 0.43)) / CV_EROSION_FINE, 0.0);
    float f1 = e1.r * 0.55 + e1.g * 0.30 + e1.b * 0.15;
    float f2 = e2.r * 0.60 + e2.g * 0.40;
    float detail_fbm = f1 * 0.72 + f2 * 0.28;

    // Wispy turbulence near cloud base, crisp rounded cauliflower lobes aloft
    float er_shape = is_cirrus ? detail_fbm : mix(detail_fbm, 1.0 - detail_fbm, smoothstep(0.0, 0.30, hf));
    // Erode inward from the 3D dimensional profile surface while preserving dense cores
    float er_weight = min(cv_shape[b].y * 1.15, 0.80) * mix(1.0, 0.65, dp);
    return clamp(cv_remap(dp, er_shape * er_weight, 1.0, 0.0, 1.0), 0.0, 1.0);
}

float cv_density(vec3 p, int b, bool full)
{
    float ng;
    return cv_density_g(p, b, full, ng);
}

// Distance along unit ray d from p to the planet-concentric sphere at altitude h (km).
float cv_to_height(vec3 p, vec3 d, float h)
{
    vec3 c = p + vec3(0.0, CV_R_PLANET, 0.0);
    float b = dot(c, d);
    float r = CV_R_PLANET + h;
    return -b + sqrt(max(b * b - dot(c, c) + r * r, 0.0));
}

// Optical depth cast by higher bands onto a point p in band b along unit direction d.
float cv_od_above(vec3 p, vec3 d, int b)
{
    float od = 0.0;
    int count = int(cv_map.w);
    if (b + 1 >= count)
    {
        return od;
    }
    vec3 dc = d.y >= CV_LIGHT_Y_MIN ? d : normalize(vec3(d.x, CV_LIGHT_Y_MIN, d.z));
    for (int k = b + 1; k < 3; ++k)
    {
        if (k >= count)
        {
            break;
        }
        vec4 L = cv_layer[k];
        vec3 x = p + dc * cv_to_height(p, dc, 0.5 * (L.x + L.y));
        float sin_e = max(dot(normalize(x + vec3(0.0, CV_R_PLANET, 0.0)), dc), CV_LIGHT_Y_MIN);
        od += cv_density(x, k, false) * cv_shape[k].x * (L.y - L.x) / sin_e;
    }
    return od;
}

float cv_hg(float c, float g)
{
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * CV_PI * pow(1.0 + g2 - 2.0 * g * c, 1.5));
}

float cv_draine(float c, float g, float a)
{
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * CV_PI * (1.0 + a * (1.0 + 2.0 * g2) / 3.0)) * (1.0 + a * c * c) / pow(1.0 + g2 - 2.0 * g * c, 1.5);
}

// Approximate Mie phase (Jendersie & d'Eon 2023, 20 um droplets) blended with a gentle back-scatter lobe
// so sunlit clouds opposite the sun stay luminous and three-dimensional.
float cv_mie(float c)
{
    float fwd = mix(cv_hg(c, 0.9946), cv_draine(c, 0.5938, 27.11), 0.4982);
    float bwd = cv_hg(c, -0.25);
    return mix(min(fwd, 1.35), bwd, 0.12);
}

// Exit distance of a ray from the camera (at origin) through the planet-concentric sphere of radius r.
float cv_sphere_far(vec3 d, float r)
{
    float b = CV_R_PLANET * d.y;
    float c = CV_R_PLANET * CV_R_PLANET - r * r;
    return -b + sqrt(max(b * b - c, 0.0));
}

// Cloud light inputs matching cloudsV.glsl / softenLightF.glsl (C++ twin: LLCloudscape::cloud_light()).
void cv_light_inputs(out vec3 sun_col, out vec3 amb_col)
{
    vec3 sun_cloud = linear_to_srgb_unclamped(srgb_to_linear(max(sunlight_color, vec3(0.0))) * cloud_light_transmittance);
    vec3 sun_srgb = sun_cloud * (1.0 - cloud_moon_blend) * cloud_color;
    vec3 tmp_ambient = ambient_color + (1.0 - ambient_color) * cloud_shadow * 0.5;
    vec3 amb_srgb = tmp_ambient * cloud_color;
    float final_scale = cv_final_scale();
    // Clamp to 1.0 before srgb_to_linear so modern PBR EEPs (e.g. KNOWN_SKY_MIDDAY) never blow out to solid white.
    sun_col = srgb_to_linear(clamp(sun_srgb * 2.0, vec3(0.0), vec3(1.0))) * final_scale;
    amb_col = srgb_to_linear(clamp(amb_srgb * 2.0, vec3(0.0), vec3(1.0))) * final_scale;
}

// Atmospheric haze between camera and cloud at dist_km (matches cloudsV.glsl below-cloud haze).
vec3 cv_haze(vec3 dir, float dist_km, vec3 col, float T)
{
    vec3 sunlight = sunlight_color * (1.0 - cloud_moon_blend);
    vec3 light_atten = (blue_density + vec3(haze_density * 0.25)) * (density_multiplier * max_y);
    vec3 combined = abs(blue_density) + vec3(abs(haze_density));
    vec3 blue_weight = blue_density / max(combined, vec3(1e-6));
    vec3 haze_weight = haze_density / max(combined, vec3(1e-6));
    float off_axis = 1.0 / max(1e-6, max(0.0, dir.y) + cv_light.y);
    sunlight *= exp(-light_atten * off_axis);
    float dist_m = min(dist_km * 1000.0, max_y / max(dir.y, 0.02));
    vec3 transparency = sqrt(exp(-combined * dist_m * density_multiplier));
    float haze_glow = max(1.0 - dot(dir, cv_light.xyz), 0.001) * glow.x;
    haze_glow = pow(haze_glow, glow.z);
    haze_glow = (1.0 - cloud_moon_blend) * (haze_glow + 0.25);
    vec3 tmp_ambient = ambient_color + (1.0 - ambient_color) * cloud_shadow * 0.5;
    sunlight *= (1.0 - cloud_shadow);
    vec3 below = blue_horizon * blue_weight * (sunlight + tmp_ambient) + (haze_horizon * haze_weight) * (sunlight * haze_glow + tmp_ambient);
    vec3 below_lin = srgb_to_linear(clamp(below * 2.0, vec3(0.0), vec3(1.0))) * cv_final_scale();
    vec3 tr = pow(clamp(transparency, vec3(0.0), vec3(1.0)), vec3(2.2));
    return col * tr + (1.0 - T) * below_lin * (1.0 - tr);
}

// Evaluate in-scattered radiance at an occupied cloud point p (4-octave Wrenninge multi-scattering,
// view-aware Beer-Powder, sky-dome occlusion, and subtle underside ground bounce).
vec3 cv_shade_sample(int b, vec3 p, float dens, float ng, int lsteps, float ct, vec3 sun_col, vec3 amb_col)
{
    vec4 L = cv_layer[b];
    vec3 sun = cv_light.xyz;
    float sigma0 = cv_shape[b].x;

    // Sun light march (growing cone of cheap taps + far tap + bands above)
    float od = 0.0;
    float ls = 0.05;
    vec3 lp = p;
    for (int j = 0; j < lsteps; ++j)
    {
        lp += sun * ls;
        od += cv_density(lp, b, false) * ls;
        ls *= 1.7;
    }
    od += cv_density(lp + sun * 1.2, b, false);
    od = od * sigma0 + cv_od_above(p, sun, b);

    // 4-octave Wrenninge multiple scattering with dual-lobe Mie phase
    float sheet_sun = mix(0.45, 1.0, L.z);
    float phase_p = cv_mie(ct);
    float scatter = 0.0;
    float oa = 1.0;
    float ob = 1.0;
    float oc = 1.0;
    for (int o = 0; o < 4; ++o)
    {
        scatter += oa * exp(-od * ob) * mix(0.25 / CV_PI, phase_p, oc);
        oa *= 0.52;
        ob *= 0.5;
        oc *= 0.5;
    }

    // View-aware Beer-Powder for crisp silver linings and deep sunlit crevices
    float powder = 1.0 - 0.65 * exp(-od * 1.4);
    float powder_eff = mix(1.0, powder, 0.4 + 0.6 * smoothstep(-0.35, 0.65, ct));

    float h = cv_height(p);
    float hf = clamp((h - L.x) / (L.y - L.x), 0.0, 1.0);

    // Sky-dome ambient occlusion from cloud above + higher bands
    vec3 up = normalize(p + vec3(0.0, CV_R_PLANET, 0.0));
    float sky_od = (cv_density(p + up * 0.25, b, false) * 0.25
                  + cv_density(p + up * 0.60, b, false) * 0.35
                  + cv_density(p + up * 1.10, b, false) * 0.45) * sigma0
                  + cv_od_above(p, up, b);
    float sky_vis = mix(0.20, 1.0, exp(-sky_od * 0.07));

    // Subtle underside ground bounce modulated by macro Worley puffs so overhead bellies keep 3D sculpture
    float belly_mod = mix(0.70, 1.15, clamp(ng * 1.5, 0.0, 1.0));
    vec3 ground_bounce = amb_col * (0.20 * (1.0 - hf) * belly_mod * L.z);

    // Normalize 4-octave Wrenninge sum (1 + 0.52 + 0.2704 + 0.1406 = 1.931) so sunlit clouds match
    // the creator's Cloud Color / Sun Color exposure instead of clipping to flat white at midday.
    vec3 direct_rad = sun_col * (cv_gain.x * (scatter * 0.52) * 4.0 * CV_PI * powder_eff * sheet_sun);
    vec3 ambient_rad = amb_col * (cv_gain.y * mix(0.24, 0.88, hf) * sky_vis) + ground_bounce;

    // Sheet thickness shading for overcast stratus
    float sheet_shade = mix(mix(0.32, 0.92, clamp(ng * 1.8, 0.0, 1.0)), 1.0, L.z);
    return (direct_rad + ambient_rad) * sheet_shade;
}

// March band b along unit ray dir (y up) with 2x empty-space skipping and 4-step entry bisection.
void cv_march_band(int b, vec3 dir, int steps, int lsteps, float jitter, float ct, vec3 sun_col, vec3 amb_col,
                   inout vec3 col, inout float T, inout float wsum)
{
    vec4 L = cv_layer[b];
    float t0 = cv_sphere_far(dir, CV_R_PLANET + L.x);
    float t1 = min(cv_sphere_far(dir, CV_R_PLANET + L.y), cv_noise[b].w);
    if (t0 >= t1)
    {
        return;
    }
    float len = t1 - t0;
    float sigma0 = cv_shape[b].x;
    int n = max(steps, min(int(ceil(len / CV_STEP_MAX_KM)), int(cv_march[b].z)));
    float warp = clamp(CV_STEP_MAX_KM * float(n) / len, 1.0, CV_STEP_WARP);

    float prev_t = t0;
    bool in_cloud = false;
    int empty_run = 0;

    for (int i = 0; i < n; )
    {
        float x = (float(i) + max(jitter, 0.02)) / float(n);
        float tt = t0 + len * pow(x, warp);
        float ds = len * warp * pow(x, warp - 1.0) / float(n);
        vec3 p = dir * tt;

        if (!in_cloud)
        {
            // Coarse empty-space skip using cheap base density (zero erosion/curl taps in clear sky)
            float cheap = cv_density(p, b, false);
            if (cheap <= CV_DENSITY_MIN)
            {
                prev_t = tt;
                i += 2;
                continue;
            }
            // Entered a cloud: step back one slot if we skipped over the boundary, then march finely
            if (i > 0)
            {
                i = max(i - 1, 0);
                x = (float(i) + max(jitter, 0.02)) / float(n);
                tt = t0 + len * pow(x, warp);
                ds = len * warp * pow(x, warp - 1.0) / float(n);
                p = dir * tt;
            }
            in_cloud = true;
            empty_run = 0;
        }

        float ng;
        float dens = cv_density_g(p, b, true, ng);

        // Bisect the cloud entry boundary so silhouettes never lock to the march step grid
        if (dens > CV_DENSITY_MIN && empty_run == 0 && prev_t < tt && i > 0)
        {
            float lo = prev_t;
            float hi = tt;
            for (int k = 0; k < 4; ++k)
            {
                float mid = 0.5 * (lo + hi);
                if (cv_density(dir * mid, b, false) > CV_DENSITY_MIN)
                {
                    hi = mid;
                }
                else
                {
                    lo = mid;
                }
            }
            ds = min(ds, tt - hi + 0.5 * (hi - lo));
            tt = 0.5 * (hi + tt);
            p = dir * tt;
            dens = cv_density_g(p, b, true, ng);
        }

        prev_t = t0 + len * pow(x, warp);

        if (dens > CV_DENSITY_MIN)
        {
            empty_run = 1; // >0 marks we are past the entry step inside this cloud
            float sigma = dens * sigma0;
            vec3 ls_rad = cv_shade_sample(b, p, dens, ng, lsteps, ct, sun_col, amb_col);
            float ext = exp(-sigma * ds);
            float absorbed = T * (1.0 - ext);
            col += ls_rad * absorbed;
            wsum += tt * absorbed;
            T *= ext;
            if (T < 0.01)
            {
                break;
            }
        }
        else
        {
            empty_run = empty_run >= 1 ? empty_run + 1 : 2;
            if (empty_run >= 3)
            {
                in_cloud = false;
                empty_run = 0;
            }
        }
        ++i;
    }
}

// Trace all cloud bands along unit dir (y up). `still` doubles steps and adds a light tap (for snapshots).
void cv_trace(vec3 dir, float jitter, bool still, out vec3 col, out float T, out float depth)
{
    col = vec3(0.0);
    T = 1.0;
    depth = 45.0;
    if (dir.y <= 0.0)
    {
        return;
    }
    vec3 sun_col;
    vec3 amb_col;
    cv_light_inputs(sun_col, amb_col);
    float ct = dot(dir, cv_light.xyz);
    float wsum = 0.0;
    int count = int(cv_map.w);
    for (int b = 0; b < 3; ++b)
    {
        if (b >= count || T < 0.01)
        {
            break;
        }
        int steps = int(cv_march[b].x) * (still ? 2 : 1);
        int lsteps = int(cv_march[b].y) + (still ? 1 : 0);
        cv_march_band(b, dir, steps, lsteps, jitter, ct, sun_col, amb_col, col, T, wsum);
    }
    if (T < 0.999)
    {
        depth = wsum / (1.0 - T);
        col = cv_haze(dir, depth, col, T);
    }
}
