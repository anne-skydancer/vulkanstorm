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
    return -along + sqrt(along * along - delta);
}

float profile(float height, float type, float detail, float anvil)
{
    float end = lerp(lerp(1.0, lerp(0.45, 1.0, detail), type), 1.0, anvil);
    float bottom = smoothstep(0.0, lerp(0.35, 0.08, type), height);
    float top = lerp(lerp(0.55, 0.15, type), 0.85, anvil);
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
    return saturate((value - limit) / (1.0 - limit));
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
    float value = cut(base.r, low - 1.0);
    float thickness = lerp(lerp(0.25, 1.0, saturate(base.g * 1.5)), 1.0, type);
    float lift = 0.12 * type;
    float raised = (fraction - lift * saturate(base.b * 1.6 - 0.2)) / (1.0 - lift);
    value *= profile(raised / thickness, type, channel == 0 ? weather.a : 0.5, anvil);
    value *= lerp(lerp(0.45, 1.0, saturate(base.g * 1.8)), 1.0, type);
    float spread = lerp(1.0, lerp(1.0, 0.55, fraction), type) + anvil * smoothstep(0.75, 0.9, fraction) * 0.9;
    float coverage = saturate(lerp(cover * 0.85 * spread, 1.0, sheet));
    value = cut(value, 1.0 - coverage);
    value *= lerp(smoothstep(0.04, 0.24, value), 1.0, sheet) * lerp(0.55, 1.0, coverage);
    if (!detailed || value <= 0) return value;

    float2 curl = cloud_vol_curl.SampleLevel(samplePoint.xz / 3.0, 0).xy * 2.0 - 1.0;
    float3 displaced = samplePoint + float3(curl.x, 0, curl.y) * 0.12 * (1.0 - fraction);
    float3 erosion = cloud_vol_erosion.SampleLevel(displaced / 0.5, 0).xyz;
    float fbm = erosion.r * 0.625 + erosion.g * 0.25 + erosion.b * 0.125;
    float edge = lerp(fbm, 1.0 - fbm, saturate(fraction * 4.0));
    return cut(value, edge * sky.cv_shape[band].y);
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
    return lerp(henyeyGreenstein(angle, 0.9946), draine(angle, 0.5938, 27.11), 0.4982);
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
    direct = decode(clamp(light * 2.0, 0.0, 2.0)) * scale;
    ambient = decode(clamp(diffuse * 2.0, 0.0, 2.0)) * scale;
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
    float3 linear = decode(clamp(below * 2.0, 0.0, 2.0)) * scaleHDR();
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

float scatter(float opticalDepth, float cosine)
{
    float value = 0;
    float scale = 1;
    for (int i = 0; i < 3; ++i)
    {
        value += scale * exp(-opticalDepth * scale) * lerp(0.25 / pi, min(phaseMie(cosine), 1.2), scale);
        scale *= 0.5;
    }
    return value;
}

// Keep pi as a separate operand in direct radiance. Mesa folds the
// adjacent literals after Slang lowering otherwise, changing the result.
float phasePi()
{
    return pi;
}

// Keep this independent of the illumination product. Combining it
// into the direct term changes the GL driver's floating-point grouping.
float powderAt(float sigma)
{
    return 1.0 - 0.6 * exp(-sigma * 0.15);
}

// Combine the two sources before applying cloud extinction. This also
// keeps their evaluation independent from the ray integration on Mesa.
float3 luminosity(float3 direct, float sunlight, float powder, float3 ambient, float fraction, float visible)
{
    return direct * sky.cv_gain.x * sunlight * 4.0 * phasePi() * powder
         + ambient * sky.cv_gain.y * lerp(0.5, 1.0, fraction) * visible;
}

float ambientVisibility(float3 p, int band, float extinction)
{
    float3 up = normalize(p + centerOffset);
    float depth = (cv_density(p + up * 0.3, band, false) * 0.3 + cv_density(p + up * 0.6, band, false) * 0.4
                 + cv_density(p + up, band, false) * 0.4) * extinction + above(p, up, band);
    return lerp(0.25, 1.0, exp(-depth * 0.012));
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
    float3 source = sky.cv_light.xyz;
    float extinction = sky.cv_shape[band].x;
    int count = max(samples, min(int(ceil(span / 0.3)), int(sky.cv_march[band].z)));
    float warp = clamp(0.3 * float(count) / span, 1.0, 1.6);
    float previous = start;
    bool inside = false;
    for (int i = 0; i < count; ++i)
    {
        float x = (float(i) + max(jitter, 0.02)) / float(count);
        float at = start + span * pow(x, warp);
        float width = span * warp * pow(x, warp - 1.0) / float(count);
        float3 point = ray * at;
        float grain;
        float sampleDensity = densityAt(point, band, true, grain);
        if (sampleDensity > minDensity && !inside && i > 0)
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
        inside = sampleDensity > minDensity;
        if (inside)
        {
            float sigma = sampleDensity * extinction;
            float sunlight = scatter(incoming(point, source, band, lightSteps, extinction), cosine);
            float powder = powderAt(sigma);
            float fraction = saturate((altitude(point) - bounds.x) / (bounds.y - bounds.x));
            float visible = ambientVisibility(point, band, extinction);
            float3 radiance = luminosity(direct, sunlight, powder, ambient, fraction, visible);
            float shade = lerp(lerp(0.55, 1.0, saturate(grain * 1.8)), 1.0, bounds.z);
            float remaining = exp(-sigma * width);
            float absorbed = transmission * (1.0 - remaining);
            integrated += radiance * shade * absorbed;
            weighted += at * absorbed;
            transmission *= remaining;
            if (transmission < 0.01) break;
        }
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
