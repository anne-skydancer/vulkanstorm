// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Anne Skydancer. Aurora Viewer volumetric cloud model,
// after Schneider and Vos (Nubis), Hillaire, Wrenninge and Jendersie/d'Eon.
// Kilometres, east/up/north about the camera. The CPU orders the three
// possible cloud bands by height and guarantees non-overlapping profiles.
__target_intrinsic(glsl, "srgb_to_linear")
float3 decode(float3 c);
__target_intrinsic(glsl, "linear_to_srgb_unclamped")
float3 encode(float3 c);

struct Volume
{
    float4 cv_layer[3];
    float4 cv_shape[3];
    float4 cv_place[3];
    float4 cv_noise[3];
    float4 cv_march[3];
    float4 cv_map;
    float4 cv_light;
    float4 cv_gain;
    float3 sunlight_color;
    float3 ambient_color;
    float3 blue_horizon;
    float3 blue_density;
    float haze_horizon;
    float haze_density;
    float cloud_shadow;
    float density_multiplier;
    float max_y;
    float3 glow;
    float3 cloud_color;
    float3 cloud_light_transmittance;
    float cloud_moon_blend;
    float sky_hdr_scale;
    int classic_mode;
};
[[vk::binding(1, 0)]] Sampler3D<float4> cloud_vol_base;
[[vk::binding(2, 0)]] Sampler3D<float4> cloud_vol_erosion;
[[vk::binding(3, 0)]] Sampler2D<float4> cloud_vol_curl;
[[vk::binding(4, 0)]] Sampler2D<float4> cloud_vol_weather;
[[vk::binding(5, 0)]] ConstantBuffer<Volume> sky;

static const float planet = 6371.0;
static const float pi = 3.14159265;
static const float minDensity = 0.002;
static const float3 centerOffset = float3(0, planet, 0);

float altitude(float3 point)
{
    return length(point + centerOffset) - planet;
}

float cv_to_height(float3 point, float3 direction, float height)
{
    float3 radial = point + centerOffset;
    float along = dot(radial, direction);
    float radius = planet + height;
    return -along + sqrt(max(along * along - dot(radial, radial) + radius * radius, 0.0));
}

float farBoundary(float3 direction, float radius)
{
    float along = planet * direction.y;
    float delta = planet * planet - radius * radius;
    return -along + sqrt(max(along * along - delta, 0.0));
}

float profile(float height, float type, float detail, float anvil, float cover)
{
    float cap = lerp(0.34, 1.0, smoothstep(0.04, 0.52, cover));
    float heap = clamp(cap * lerp(0.62, 1.0, detail), 0.28, 1.0);
    float end = lerp(lerp(1.0, heap, type), 1.0, anvil);
    float bottom = smoothstep(0.0, lerp(0.22, 0.14, type), height);
    float top = lerp(lerp(0.65, 0.45, type), 0.82, anvil);
    return bottom * (1.0 - smoothstep(top * end, end, height));
}

float3 noiseSpace(float3 point, float height, int band)
{
    float2 horizontal = point.xz;
    float stretch = sky.cv_noise[band].z;
    if (stretch > 1)
    {
        float2 wind = sky.cv_map.yz;
        horizontal = float2(dot(horizontal, wind) / stretch, horizontal.y * wind.x - horizontal.x * wind.y);
    }
    horizontal += sky.cv_noise[band].xy;
    return float3(horizontal.x, height, horizontal.y);
}

float4 baseNoise(float3 position, int band)
{
    float3 uvw = float3(position.x, position.y * 2.1, position.z) / sky.cv_shape[band].w;
    float4 base = cloud_vol_base.SampleLevel(uvw, 0);
    float fade = sky.cv_march[band].w;
    if (fade > 0) base = lerp(base, cloud_vol_base.SampleLevel(uvw * 2, 0), fade);
    return base;
}

float cut(float value, float limit)
{
    return saturate((value - limit) / max(1.0 - limit, 1e-6));
}

// Only the primary view march pays for curl and fine erosion. Ground,
// higher band and ambient occlusion rays sample the same coarse field.
float densityAt(float3 point, int band, bool detailed, out float grain)
{
    grain = 0;
    float4 bounds = sky.cv_layer[band];
    float height = altitude(point);
    float fraction = (height - bounds.x) / (bounds.y - bounds.x);
    if (fraction <= 0 || fraction >= 1) return 0;
    float4 placement = sky.cv_place[band];
    float4 weather = cloud_vol_weather.SampleLevel((point.xz + placement.xy) / sky.cv_map.x, 0);
    int channel = int(placement.w);
    float cover = weather[channel] * bounds.w;
    if (cover < 0.01) return 0;

    float type = bounds.z;
    float sheet = placement.z;
    float anvil = sky.cv_shape[band].z;
    float3 samplePoint = noiseSpace(point, height, band);
    float4 base = baseNoise(samplePoint, band);
    grain = base.g;
    float low = base.g * 0.625 + base.b * 0.25 + base.a * 0.125;
    // The light and view marches share the same macro density. A negative
    // cut threshold lifts empty noise and closes the gaps at midday.
    float value = cut(base.r, (1.0 - low) * 0.45);
    float thickness = lerp(lerp(0.30, 1.0, saturate(base.g * 1.5)), 1.0, type);
    float lift = 0.14 * type;
    float raised = saturate((fraction - lift * saturate(base.b * 1.5 - 0.2)) / (1.0 - lift));
    value *= profile(raised / thickness, type, channel == 0 ? weather.a : 0.5, anvil, cover);
    value *= lerp(lerp(0.48, 1.0, saturate(base.g * 1.8)), 1.0, type);
    float spread = lerp(1.0, lerp(1.0, 0.72, fraction * fraction), type)
                 + anvil * smoothstep(0.72, 0.92, fraction) * 0.95;
    float coverage = saturate(lerp(cover * 0.85 * spread, max(cover, 0.85), smoothstep(0.45, 1.0, sheet)));
    value = cut(value, 1.0 - coverage);
    value *= lerp(smoothstep(0.03, 0.22, value), 1.0, sheet) * lerp(0.55, 1.0, coverage);
    if (!detailed || value <= 0) return value;

    bool cirrus = sky.cv_noise[band].z > 1.0;
    float billow = sky.cv_gain.z * type;
    float2 flow = samplePoint.xz + float2(billow * 0.4, -billow * 0.25);
    float2 curl = cloud_vol_curl.SampleLevel(flow / 3.0, 0).xy * 2.0 - 1.0;
    float amount = cirrus ? 0.45 : 0.20 * (1.0 - 0.65 * fraction);
    float3 displaced = samplePoint + float3(curl.x * amount, -billow * 0.55, curl.y * amount);
    float3 coarse = cloud_vol_erosion.SampleLevel(displaced / 0.5, 0).xyz;
    float2 fine = cloud_vol_erosion.SampleLevel((displaced + float3(0.17, 0.31, 0.43)) / 0.25, 0).xy;
    float macroNoise = coarse.r * 0.55 + coarse.g * 0.30 + coarse.b * 0.15;
    float fineNoise = fine.r * 0.60 + fine.g * 0.40;
    float fbm = macroNoise * 0.72 + fineNoise * 0.28;
    float edge = cirrus ? fbm : lerp(fbm, 1.0 - fbm, smoothstep(0.0, 0.30, fraction));
    float erosion = min(sky.cv_shape[band].y * 1.15, 0.80) * lerp(1.0, 0.65, value);
    return cut(value, edge * erosion);
}

float cv_density(float3 point, int band, bool detailed)
{
    float grain;
    return densityAt(point, band, detailed, grain);
}

float above(float3 point, float3 direction, int band)
{
    int count = int(sky.cv_map.w);
    if (band + 1 >= count) return 0;
    float3 ray = direction.y >= 0.05 ? direction : normalize(float3(direction.x, 0.05, direction.z));
    float opticalDepth = 0;
    for (int i = band + 1; i < 3; ++i)
    {
        if (i >= count) break;
        float2 height = sky.cv_layer[i].xy;
        float3 p = point + ray * cv_to_height(point, ray, 0.5 * (height.x + height.y));
        float elevation = max(dot(normalize(p + centerOffset), ray), 0.05);
        opticalDepth += cv_density(p, i, false) * sky.cv_shape[i].x * (height.y - height.x) / elevation;
    }
    return opticalDepth;
}

float henyeyGreenstein(float angle, float g)
{
    float squared = g * g;
    return (1.0 - squared) / (4.0 * pi * pow(1.0 + squared - 2.0 * g * angle, 1.5));
}

float draine(float angle, float g, float a)
{
    float squared = g * g;
    return (1.0 - squared) / (4.0 * pi * (1.0 + a * (1.0 + 2.0 * squared) / 3.0))
        * (1.0 + a * angle * angle) / pow(1.0 + squared - 2.0 * g * angle, 1.5);
}

float phaseMie(float angle)
{
    float forward = lerp(henyeyGreenstein(angle, 0.9946), draine(angle, 0.5938, 27.11), 0.4982);
    return lerp(min(forward, 1.35), henyeyGreenstein(angle, -0.25), 0.12);
}

float scaleHDR()
{
    return sky.sky_hdr_scale * (sky.classic_mode > 0 ? 1.1 : 1.0);
}

float3 ambientSky()
{
    return sky.ambient_color + (1.0 - sky.ambient_color) * sky.cloud_shadow * 0.5;
}

void illumination(out float3 direct, out float3 ambient)
{
    float3 filtered = encode(decode(max(sky.sunlight_color, 0.0)) * sky.cloud_light_transmittance);
    float3 light = filtered * (1.0 - sky.cloud_moon_blend) * sky.cloud_color;
    float3 diffuse = ambientSky() * sky.cloud_color;
    float scale = scaleHDR();
    direct = decode(clamp(light * 2.0, 0.0, 1.0)) * scale;
    ambient = decode(clamp(diffuse * 2.0, 0.0, 1.0)) * scale;
}

float3 hazeAt(float3 direction, float distance, float3 integrated, float transmission)
{
    float3 light = sky.sunlight_color * (1.0 - sky.cloud_moon_blend);
    float3 extinction = (sky.blue_density + sky.haze_density * 0.25) * (sky.density_multiplier * sky.max_y);
    float3 total = abs(sky.blue_density) + abs(sky.haze_density);
    float3 blueWeight = sky.blue_density / max(total, 1e-6);
    float3 hazeWeight = sky.haze_density / max(total, 1e-6);
    float path = 1.0 / max(1e-6, max(0.0, direction.y) + sky.cv_light.y);
    light *= exp(-extinction * path);
    float meters = min(distance * 1000.0, sky.max_y / max(direction.y, 0.02));
    float3 transparency = sqrt(exp(-total * meters * sky.density_multiplier));
    float glow = max(1.0 - dot(direction, sky.cv_light.xyz), 0.001) * sky.glow.x;
    glow = (1.0 - sky.cloud_moon_blend) * (pow(glow, sky.glow.z) + 0.25);
    float3 ambient = ambientSky();
    light *= 1.0 - sky.cloud_shadow;
    float3 below = sky.blue_horizon * blueWeight * (light + ambient)
                 + sky.haze_horizon * hazeWeight * (light * glow + ambient);
    float3 linear = decode(clamp(below * 2.0, 0.0, 1.0)) * scaleHDR();
    float3 fade = pow(saturate(transparency), 2.2);
    return integrated * fade + (1.0 - transmission) * linear * (1.0 - fade);
}

float incoming(float3 point, float3 source, int band, int steps, float extinction)
{
    float stepSize = 0.05;
    float3 p = point;
    float depth = 0;
    for (int i = 0; i < steps; ++i)
    {
        p += source * stepSize;
        depth += cv_density(p, band, false) * stepSize;
        stepSize *= 1.7;
    }
    depth += cv_density(p + source * 1.2, band, false);
    return depth * extinction + above(point, source, band);
}

float ambientVisibility(float3 p, int band, float extinction)
{
    float3 up = normalize(p + centerOffset);
    float depth = (cv_density(p + up * 0.25, band, false) * 0.25 + cv_density(p + up * 0.60, band, false) * 0.35
                 + cv_density(p + up * 1.10, band, false) * 0.45) * extinction + above(p, up, band);
    return lerp(0.20, 1.0, exp(-depth * 0.07));
}

float3 shadeSample(int band, float3 p, float grain, int steps, float cosine, float3 direct, float3 ambient)
{
    float4 bounds = sky.cv_layer[band];
    float extinction = sky.cv_shape[band].x;
    float optical = incoming(p, sky.cv_light.xyz, band, steps, extinction);
    float sunlight = 0;
    float weight = 1;
    float scale = 1;
    float direction = 1;
    float phase = phaseMie(cosine);
    [ForceUnroll]
    for (int i = 0; i < 4; ++i)
    {
        sunlight += weight * exp(-optical * scale) * lerp(0.25 / pi, phase, direction);
        weight *= 0.52;
        scale *= 0.5;
        direction *= 0.5;
    }
    float powder = 1.0 - 0.65 * exp(-optical * 1.4);
    float powderWeight = lerp(1.0, powder, 0.4 + 0.6 * smoothstep(-0.35, 0.65, cosine));
    float fraction = saturate((altitude(p) - bounds.x) / (bounds.y - bounds.x));
    float visible = ambientVisibility(p, band, extinction);
    float belly = lerp(0.70, 1.15, saturate(grain * 1.5));
    float3 bounce = ambient * (0.20 * (1.0 - fraction) * belly * bounds.z);
    float3 sun = direct * (sky.cv_gain.x * (sunlight * 0.52) * 4.0 * pi * powderWeight * lerp(0.45, 1.0, bounds.z));
    float3 diffuse = ambient * (sky.cv_gain.y * lerp(0.24, 0.88, fraction) * visible) + bounce;
    return (sun + diffuse) * lerp(lerp(0.32, 0.92, saturate(grain * 1.8)), 1.0, bounds.z);
}

// Narrow the first occupied interval before integrating. The next step
// still starts at the nominal sample distance, never at the refined hit.
void march(int band, float3 ray, int samples, int lightSteps, float jitter, float cosine,
           float3 direct, float3 ambient, inout float3 integrated, inout float transmission, inout float weighted)
{
    float4 bounds = sky.cv_layer[band];
    float start = farBoundary(ray, planet + bounds.x);
    float end = min(farBoundary(ray, planet + bounds.y), sky.cv_noise[band].w);
    if (start >= end) return;
    float span = end - start;
    float extinction = sky.cv_shape[band].x;
    int count = max(samples, min(int(ceil(span / 0.3)), int(sky.cv_march[band].z)));
    float warp = clamp(0.3 * float(count) / span, 1.0, 1.6);
    float previous = start;
    bool inside = false;
    int emptyRun = 0;
    for (int i = 0; i < count; )
    {
        float x = (float(i) + max(jitter, 0.02)) / float(count);
        float at = start + span * pow(x, warp);
        float width = span * warp * pow(x, warp - 1.0) / float(count);
        float3 point = ray * at;
        // Probe every second step in open air. Revisit the skipped
        // neighbour on entry, then take full steps through the cloud.
        if (!inside)
        {
            if (cv_density(point, band, false) <= minDensity)
            {
                previous = at;
                i += 2;
                continue;
            }
            if (i > 0)
            {
                --i;
                x = (float(i) + max(jitter, 0.02)) / float(count);
                at = start + span * pow(x, warp);
                width = span * warp * pow(x, warp - 1.0) / float(count);
                point = ray * at;
            }
            inside = true;
            emptyRun = 0;
        }
        float grain;
        float sampleDensity = densityAt(point, band, true, grain);
        if (sampleDensity > minDensity && emptyRun == 0 && previous < at && i > 0)
        {
            float left = previous;
            float right = at;
            for (int k = 0; k < 4; ++k)
            {
                float middle = 0.5 * (left + right);
                if (cv_density(ray * middle, band, false) > minDensity) right = middle;
                else left = middle;
            }
            width = min(width, at - right + 0.5 * (right - left));
            at = 0.5 * (right + at);
            point = ray * at;
            sampleDensity = densityAt(point, band, true, grain);
        }
        previous = start + span * pow(x, warp);
        if (sampleDensity > minDensity)
        {
            emptyRun = 1;
            float sigma = sampleDensity * extinction;
            float3 radiance = shadeSample(band, point, grain, lightSteps, cosine, direct, ambient);
            float remaining = exp(-sigma * width);
            float absorbed = transmission * (1.0 - remaining);
            integrated += radiance * absorbed;
            weighted += at * absorbed;
            transmission *= remaining;
            if (transmission < 0.01) break;
        }
        else
        {
            emptyRun = emptyRun >= 1 ? emptyRun + 1 : 2;
            if (emptyRun >= 3)
            {
                inside = false;
                emptyRun = 0;
            }
        }
        ++i;
    }
}

void cv_trace(float3 direction, float jitter, bool still,
              out float3 color, out float transmission, out float depth)
{
    color = 0;
    transmission = 1;
    depth = 45;
    if (direction.y <= 0) return;
    float3 direct, ambient;
    illumination(direct, ambient);
    float cosine = dot(direction, sky.cv_light.xyz);
    float weighted = 0;
    int count = int(sky.cv_map.w);
    for (int band = 0; band < 3; ++band)
    {
        if (band >= count || transmission < 0.01) break;
        int samples = int(sky.cv_march[band].x) * (still ? 2 : 1);
        int lightSteps = int(sky.cv_march[band].y) + (still ? 1 : 0);
        march(band, direction, samples, lightSteps, jitter, cosine, direct, ambient, color, transmission, weighted);
    }
    if (transmission < 0.999)
    {
        depth = weighted / (1.0 - transmission);
        color = hazeAt(direction, depth, color, transmission);
    }
}

// Reachability root for the three library exports, stripped after lowering.
[shader("fragment")]
float4 checkVolume(float4 position : SV_Position) : SV_Target
{
    float3 radiance;
    float transmission, distance;
    cv_trace(position.xyz, position.w, position.w < 1, radiance, transmission, distance);
    return float4(radiance, transmission + distance);
}
