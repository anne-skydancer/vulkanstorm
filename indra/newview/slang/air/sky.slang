// SPDX-License-Identifier: GPL-3.0-or-later
// Celestial dome. The catalogue and packed Milky Way textures match
// llnightsky.h and lldrawpoolwlsky.cpp. Directions are in region axes.
#include "dome.slang"

__target_intrinsic(glsl, "srgb_to_linear")
float3 decode(float3 value);

struct Sky
{
    float sun_moon_blend;
    float moon_halo_weight;
    float moisture_level;
    float droplet_radius;
    float ice_level;
    float3 night_sky_axes[3];
    float4 night_sky_params;
    float sky_hdr_scale;
#ifdef HAS_HDRI
    float hdri_split_screen;
    float3x3 env_mat;
#endif
};
[[vk::binding(0, 0)]] ConstantBuffer<Sky> sky;
[[vk::binding(1, 0)]] Sampler2D<float4> rainbow_map;
[[vk::binding(2, 0)]] Sampler2D<float4> halo_map;
[[vk::binding(3, 0)]] Sampler2D<float4> night_sky_cells;
[[vk::binding(4, 0)]] Sampler2D<float4> night_sky_stars;
[[vk::binding(5, 0)]] Sampler2D<uint4> night_sky_milky_way;
#ifdef HAS_HDRI
[[vk::binding(6, 0)]] Sampler2D<float4> environmentMap;
#endif

float3 rainbow(float cosine)
{
    float angle = saturate(-0.575 - cosine);
    float y = clamp(angle, 0.0, 0.25) + max(0.0, angle - 0.25) * 4.2857;
    float x = (sky.droplet_radius - 5.0) / 1024.0;
    return pow(rainbow_map.Sample(float2(x + 0.5, y)).rgb, 1.8) * sky.moisture_level;
}

float3 iceHalo(float cosine)
{
    float c = clamp(cosine, 0.1, 1.0);
    return halo_map.Sample(float2(0, sqrt(saturate(1.0 - c * c)))).rgb * sky.ice_level;
}

// Match the catalogue's face tie-break at edges and corners. Each
// face has 24*24 cells, addressed through a packed row of 64 offsets.
int catalogueCell(float3 q)
{
    float3 axis = abs(q);
    int face;
    float2 uv;
    float divisor;
    if (axis.x >= axis.y && axis.x >= axis.z)
    {
        face = q.x >= 0 ? 0 : 1;
        uv = q.yz;
        divisor = axis.x;
    }
    else if (axis.y >= axis.z)
    {
        face = q.y >= 0 ? 2 : 3;
        uv = q.xz;
        divisor = axis.y;
    }
    else
    {
        face = q.z >= 0 ? 4 : 5;
        uv = q.xy;
        divisor = axis.z;
    }
    int2 cell = int2(clamp(floor((uv / max(divisor, 1e-20) * 0.5 + 0.5) * 24.0), 0.0, 23.0));
    return face * 24 * 24 + cell.y * 24 + cell.x;
}

int firstStar(int cell)
{
    return int(night_sky_cells.Load(int3(cell % 64, cell / 64, 0)).r);
}

float4 record(int index)
{
    return night_sky_stars.Load(int3(index % 1024, index / 1024, 0));
}

uint3 variation(uint3 point)
{
    uint3 v = point * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return v;
}

float3 galactic(float3 direction)
{
    return float3(dot(float3(-0.0548756, -0.8734371, -0.4838350), direction),
                  dot(float3(0.4941094, -0.4448296, 0.7469822), direction),
                  dot(float3(-0.8676661, -0.1980764, 0.4559838), direction));
}

float3 galacticTap(int2 at)
{
    int2 texel = int2((at.x + 2048) % 2048, clamp(at.y, 0, 511));
    uint packed = night_sky_milky_way.Load(int3(texel, 0)).x;
    return float3(packed & 255u, (packed >> 8u) & 255u, (packed >> 16u) & 255u);
}

float3 milkyWay(float3 q, float3 ax, float3 ay, float footprint)
{
    const float extent = 0.785398163;
    const float cell = extent * 2.0 / 1024.0;
    const float sigma = 0.6;
    float3 direction = galactic(q);
    float latitude = asin(clamp(direction.z, -1.0, 1.0));
    if (abs(latitude) >= extent) return 0;
    float longitude = atan2(direction.y, direction.x);
    float2 uv = float2((longitude / 6.28318531 + 0.5) * 2048.0,
                       (latitude / extent * 0.5 + 0.5) * 512.0) - 0.5;
    int2 at = int2(floor(uv));
    float2 f = uv - floor(uv);
    float3 row0 = lerp(galacticTap(at), galacticTap(at + int2(1, 0)), f.x);
    float3 row1 = lerp(galacticTap(at + int2(0, 1)), galacticTap(at + 1), f.x);
    float3 data = lerp(row0, row1, f.y);
    if (data.x + data.y < 0.5) return 0;
    float glow = (data.x / 255.0) * (data.x / 255.0);
    float warm = saturate((data.z / 100.0 - 0.45) / 0.9);
    float3 tint = lerp(float3(0.82, 0.88, 1.0), float3(1.0, 0.87, 0.70), warm);
    float3 light = tint * glow * 0.12;
    float sparkle = 1.0 - smoothstep(0.8 * cell, 1.6 * cell, footprint);
    float chance = 1.0 - exp(-(glow * 2.0 + data.y / 16.0 / 4.0));
    if (sparkle <= 0.0 || chance < 0.002) return light;

    // Invert the tangent-to-pixel Jacobian only when the unresolved
    // stellar component is visible at this angular pixel footprint.
    float3 east = float3(-sin(longitude), cos(longitude), 0.0);
    float3 north = float3(-sin(latitude) * cos(longitude), -sin(latitude) * sin(longitude), cos(latitude));
    float3 gx = galactic(ax);
    float3 gy = galactic(ay);
    float2 jx = float2(dot(east, gx), dot(north, gx));
    float2 jy = float2(dot(east, gy), dot(north, gy));
    float det = jx.x * jy.y - jy.x * jx.y;
    if (abs(det) < 1e-20) return light;
    float2x2 inverse = float2x2(float2(jy.y, -jx.y), float2(-jy.x, jx.x)) * (1.0 / det);
    float2 center = uv * 2.0 + 0.5;
    int2 first = int2(floor(center)) - 1;
    float reach = cell * max(cos(latitude), 0.1) / max(footprint, 1e-9);
    float3 field = 0;
    for (int k = 0; k < 9; ++k)
    {
        int2 current = first + int2(k % 3, k / 3);
        uint3 hash = variation(uint3((current.x + 4096) % 4096, current.y + 4, 0x5717u));
        float3 random = float3(hash & 0xffffu) / 65535.0;
        if (random.z >= chance) continue;
        float2 delta = (float2(current) + random.xy - center) * float2(cell * cos(latitude), cell);
        float2 offset = mul(delta, inverse);
        float distance2 = dot(offset, offset) / (sigma * sigma);
        float fade = 1.0 - smoothstep(0.5 * reach, reach, sqrt(dot(offset, offset)));
        // Both limits are already available. One combined predicate
        // keeps the driver's arithmetic for the stellar edge stable.
        if (all(bool2(distance2 < 9.0, fade > 0.0)))
        {
            float u = lerp(0.0316, 1.0, float(hash.z >> 16u) / 65535.0);
            float weight = 0.518 * pow(u, -0.6);
            float hue = float((hash.x >> 16u) & 255u) / 255.0 - 0.5;
            field += weight * fade * exp(-0.5 * distance2) * (1.0 + float3(0.12, 0, -0.12) * hue);
        }
    }
    float density = abs(det) / (cell * cell * max(cos(latitude), 0.1));
    float kept = 0.75 * reach / sigma;
    float area = 6.2831853 * sigma * sigma * (1.0 - exp(-0.5 * kept * kept));
    float mean = max(chance * area * density, 0.6);
    float3 points = lerp(float3(1), field / mean, sparkle);
    return light * (0.45 + (1.0 - 0.45) * points);
}

float3 catalogueAxes(float3 direction)
{
    return float3(dot(direction, sky.night_sky_axes[0]), dot(direction, sky.night_sky_axes[1]),
                  dot(direction, sky.night_sky_axes[2]));
}

float3 starField(float3 direction, float3 dx, float3 dy, float footprint, float3 background)
{
    float gain = sky.night_sky_params.x;
    if (gain <= 0 || direction.z <= 0) return 0;
    float extinction = exp(-0.3 * (1.0 / (direction.z + 0.025) - 1.0));
    float luminance = dot(background, float3(0.2126, 0.7152, 0.0722)) / 0.045;
    float squared = luminance * luminance;
    float glare = 1.0 / (1.0 + squared * squared);
    if (gain * extinction * glare < 0.003) return 0;

    float3 q = catalogueAxes(direction);
    float time = sky.night_sky_params.z;
    int cell = catalogueCell(q);
    int first = firstStar(cell);
    int limit = min(firstStar(cell + 1), first + 96);
    float3 result = 0;
    for (int i = first; i < limit; ++i)
    {
        float4 source = record(2 * i);
        float4 color = record(2 * i + 1);
        float sigma = min(footprint * color.w, 0.021 / 12.0);
        float3 offset = q - source.xyz;
        float r2 = dot(offset, offset) / (sigma * sigma);
        if (source.w > 0.3 && r2 < 144.0)
            result += color.rgb * (source.w - 0.3) * 0.05 * exp(-0.5 * r2 / 16.0);
        if (r2 < 9.0)
        {
            uint3 point = uint3(int3(floor(source.xyz * 4096.0)) + 8192);
            float seed = float(variation(point).x >> 8u) / 16777216.0;
            float depth = lerp(0.35, 0.05, saturate(direction.z * 2.0));
            float wave = sin(time * (2.3 + 3.1 * seed) + seed * 40.0)
                       * sin(time * (0.9 + 1.3 * seed) + seed * 17.0);
            result += color.rgb * source.w * exp(-0.5 * r2) * (1.0 + depth * wave);
        }
    }
    if (sky.night_sky_params.y > 0)
        result += milkyWay(q, catalogueAxes(dx), catalogueAxes(dy), footprint) * sky.night_sky_params.y;
    return result * gain * extinction * glare;
}

float3 encodeNight(float3 value)
{
    float3 low = value * 12.92;
    float3 high = 1.055 * pow(max(value, 0.0), 1.0 / 2.4) - 0.055;
    return select(value < 0.0031308, low, high);
}

[shader("fragment")]
SkySurface skyF(float3 vary_HazeColor : TEXCOORD0, float vary_LightNormPosDot : TEXCOORD1,
                float vary_MoonNormPosDot : TEXCOORD2, float3 vary_sky_dir : TEXCOORD3
#ifdef HAS_HDRI
                , float4 vary_position : TEXCOORD4, float3 vary_rel_pos : TEXCOORD5
#endif
)
{
    float3 direction = normalize(vary_sky_dir.zxy);
    float3 dx = ddx(direction);
    float3 dy = ddy(direction);
    float footprint = max(max(length(dx), length(dy)), 1e-6);
#ifdef HAS_HDRI
    if (-(vary_position.x / vary_position.w) > (1.0 - sky.hdri_split_screen) * 2.0 - 1.0)
    {
        const float pi = 3.14159265;
        float3 p = mul(normalize(vary_rel_pos), sky.env_mat);
        float2 uv = float2(atan2(p.z, p.x) + pi, acos(p.y)) / float2(2.0 * pi, pi);
        float3 color = environmentMap.SampleLevel(uv, 0).rgb * sky.sky_hdr_scale;
        SkySurface environment = packSky(float4(min(color, 1073741824.0), 1), 0);
        environment.normal.w = 1; // GBUFFER_FLAG_HAS_HDRI
        return environment;
    }
#endif
    float3 color = vary_HazeColor;
    float solar = 1.0 - sky.sun_moon_blend;
    if (solar > 0)
    {
        float3 halo = iceHalo(vary_LightNormPosDot);
        color += solar * rainbow(vary_LightNormPosDot);
        color += solar * halo;
    }
    if (sky.moon_halo_weight > 0)
        color += sky.moon_halo_weight * (rainbow(vary_MoonNormPosDot) + iceHalo(vary_MoonNormPosDot));
    color = clamp(color * 2.0, 0.0, 5.0);
    if (sky.night_sky_params.x > 0)
    {
        float scale = max(sky.sky_hdr_scale, 0.01);
        float3 linear = decode(color);
        float3 stars = starField(direction, dx, dy, footprint, linear * scale);
        if (any(stars > 0)) color = encodeNight(linear + stars / scale);
    }
    return packSky(float4(color, 1), 0);
}
