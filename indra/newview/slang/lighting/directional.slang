// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer
// Stochastic sunlight and moonlight. Only the standard projector entry
// shares this object. The optional proxy and packet receivers link alone.
#define DIRECTIONAL 1
#define PACKET 0
#include "receiver.slang"

Sampler2D<float> shadowMap0;
Sampler2D<float> shadowMap1;
Sampler2D<float> shadowMap2;
Sampler2D<float> shadowMap3;

float2 uvScale(float4x4 m) { __intrinsic_asm "shadowUVScale"; }
float depthScale(float4x4 m) { __intrinsic_asm "shadowDepthScale"; }
float texelMetres(float4x4 m, float2 res) { __intrinsic_asm "shadowTexelMetres"; }
float2 gradient(float4x4 m, float3 n) { __intrinsic_asm "shadowPlaneGradient"; }
float worldBias(float texel, float scale, float bias) { __intrinsic_asm "shadowWorldBias"; }
float footprint() { __intrinsic_asm "(SHADOW_FOOTPRINT_M)"; }

float ign(float2 p)
{
    return frac(52.9829189 * frac(.06711056 * p.x + .00583715 * p.y));
}

float2 stNoise()
{
    float2 p = pixelCoord() + 5.588238 * float(shadow_st_frame & 63);
    return float2(ign(p), ign(p.yx + float2(113, 71)));
}

float4 sunQuad(Sampler2D<float> cascade, float2 uv, float2 resolution, float3 c,
               float2 slope, float bias, float limit, out float4 reference, out float4 weights)
{
    float2 t = uv * resolution - .5;
    float2 b = clamp(floor(t), 0., resolution - 2.);
    float2 f = clamp(t - b, 0., 1.);
    weights = bilinear(f);
    float2 offset = (b + .5) / resolution - c.xy;
    float2 e = 1. / resolution;
    float4 dx = offset.x + float4(0, e.x, e.x, 0);
    float4 dy = offset.y + float4(e.y, e.y, 0, 0);
    reference = c.z - bias + clamp(slope.x * dx + slope.y * dy, -limit, 0.);
    return cascade.GatherRed((b + 1.) / resolution);
}

float march(Sampler2D<float> cascade, float2 resolution, float4 start, float2 slope,
            float bias, float limit, float4 rays[8], float maximum, float minimum, int steps, float jitter)
{
    float3 c = start.xyz / start.w;
    float visibility = 0;
    float inverse = 1. / float(steps + 1);
    for (int k = 0; k < 8; ++k)
    {
        float j = frac(jitter + .618034 * float(k));
        float blocked = 0;
        bool behind = false;
        float t = 0;
        float3 q = c;
        float3 direction = rays[k].xyz / start.w;
        for (int i = 0; i < steps && blocked < .999; ++i)
        {
            float u = i + 1 < steps ? (float(i + 1) + j) * inverse : 1.;
            float next = maximum * u * u;
            float3 p = c + next * direction;
            float2 uv = c.xy + max(t, minimum) * direction.xy;
            float4 reference, weights;
            float4 z = sunQuad(cascade, uv, resolution, c, slope, bias, limit, reference, weights);
            float slack = .25 * (q.z - p.z) + 1.e-4;
            bool4 crossed = (z < reference) & (z < q.z) & (z > p.z - slack);
            bool4 under = behind ? ((z < reference) & (z > q.z)) : bool4(false);
            bool4 hit = crossed | under;
            if (any(hit)) hit = hit | (z < min(q.z, reference));
            blocked = max(blocked, dot(float4(hit), weights));
            behind = behind || any(z < min(p.z - slack, reference));
            q = p;
            t = next;
        }
        if (blocked < .999)
        {
            float2 uv = c.xy + max(t, minimum) * direction.xy;
            float4 reference, weights;
            float4 z = sunQuad(cascade, uv, resolution, c, slope, bias, limit, reference, weights);
            bool4 hit = ((z < q.z) | (bool4(behind) & (z > q.z))) & (z < reference);
            blocked = max(blocked, dot(float4(hit), weights));
        }
        visibility += 1. - blocked;
    }
    return visibility / 8.;
}

// Keep the index-dependent phase and square root inside a function. With
// the eight calls expanded, Slang would otherwise pre-round a constant
// radius and share both tangent products across the trigonometric terms.
float4 discSample(int i, float halfAngle, float rotation, float3 u, float3 v, float3 light, float4x4 m)
{
    float r = sqrt((float(i) + .5) / 8.);
    float phase = float(i) * 2.39996323 + rotation;
    float3 ray = light + (halfAngle * r * cos(phase)) * u + (r * halfAngle * sin(phase)) * v;
    return mul(float4(ray, 0), m);
}

void discRays(float4x4 m, float3 light, float halfAngle, float rotation, out float4 rays[8])
{
    float3 u = normalize(cross(light, abs(light.x) < .9 ? float3(1,0,0) : float3(0,1,0)));
    float3 v = cross(light, u);
    [ForceUnroll]
    for (int i = 0; i < 8; ++i)
    {
        rays[i] = discSample(i, halfAngle, rotation, u, v, light, m);
    }
}

float stCascade(Sampler2D<float> cascade, int index, float3 p, float3 n,
                float sine, float3 light, float2 noise)
{
    float4x4 m = shadow_matrix[index];
    float texel = texelMetres(m, shadow_res);
    float scale = depthScale(m);
    float bias = worldBias(texel, scale, depthBias());
    float limit = worldBias(texel, scale, planeLimit());
    float cosine = dot(n, light);
    float lit = smoothstep(-.05, .25, cosine);
    float term = smoothstep(-.15, .05, cosine) * (1. - lit);
    float3 offset = p + n * (normalOffset() * texel * sine * lit) + light * (.75 * texel * term);
    float4 start = mul(float4(offset, 1), m);
    float2 slope = gradient(m, n);
    float reach = index == 0 ? 4. : index == 1 ? 8. : index == 2 ? 16. : 32.;
    float halfAngle = max(.5 * shadow_light_size, 1.25 * texel / reach);
    float maximum = min(reach, footprint() / halfAngle);
    float minimum = min(maximum, texel / halfAngle);

    float4 rays[8];
    float diameter = .5 * shadow_light_size * reach / texel;
    float stochastic = smoothstep(.75, 1.25, diameter);
    if (noise.x >= stochastic)
    {
        // Four opposite pairs anchored to the map for small discs.
        const float c = .92387953, s = .38268343;
        const float2 a = .25 * sqrt(3.) * float2(c, s);
        const float2 b = .25 * sqrt(13.) * float2(s, c);
        const float2 taps[4] = {a, b, float2(-a.y, a.x), float2(-b.y, b.x)};
        float4 axis = mul(float4(light, 0), m);
        float2 radius = halfAngle * uvScale(m);
        for (int i = 0; i < 4; ++i)
        {
            float4 delta = float4(radius * taps[i], 0, 0);
            rays[i] = axis + delta;
            rays[i + 4] = axis - delta;
        }
    }
    else
    {
        discRays(m, light, halfAngle, 6.28318531 * (noise.x / stochastic), rays);
    }
    int steps = clamp(int(ceil(maximum * halfAngle / texel)), 2, 8);
    return march(cascade, shadow_res, start, slope, bias, limit, rays, maximum, minimum, steps, noise.y);
}

float chooseCascade(int index, float3 p, float3 n, float sine, float3 light, float2 noise)
{
    if (index == 0) return stCascade(shadowMap0, 0, p, n, sine, light, noise);
    if (index == 1) return stCascade(shadowMap1, 1, p, n, sine, light, noise);
    if (index == 2) return stCascade(shadowMap2, 2, p, n, sine, light, noise);
    return stCascade(shadowMap3, 3, p, n, sine, light, noise);
}

float sampleDirectionalShadow(float3 pos, float3 norm, float2 screen)
{
    __requirePrelude("vec2 shadowUVScale(mat4);");
    __requirePrelude("float shadowDepthScale(mat4);");
    __requirePrelude("float shadowTexelMetres(mat4, vec2);");
    __requirePrelude("vec2 shadowPlaneGradient(mat4, vec3);");
    __requirePrelude("float shadowWorldBias(float, float, float);");
    if (primary_shadow_strength <= 0.) return 1.;
    float3 light = normalize(primary_light_dir);
    float d = -length(pos);
    if (d <= -shadow_clip.w) return 1.;
    float sine;
    float3 n = receiverGeometry(screen, pos, norm, light, sine);
    float4 nearSplit = shadow_clip * -.75;
    float4 farSplit = shadow_clip * -1.25;
    float4 span = nearSplit - farSplit;
    float4 w;
    w.w = d < nearSplit.z ? 1. - max(d - farSplit.z, 0.) / span.z : 0.;
    w.z = d < nearSplit.y && d > farSplit.z ?
        1. - max(d - farSplit.y, 0.) / span.y - max(nearSplit.z - d, 0.) / span.z : 0.;
    w.y = d < nearSplit.x && d > farSplit.y ?
        1. - max(d - farSplit.x, 0.) / span.x - max(nearSplit.y - d, 0.) / span.y : 0.;
    w.x = d > farSplit.x ? 1. - max(nearSplit.x - d, 0.) / span.x : 0.;
    float total = max(w.x, 0.) + max(w.y, 0.) + max(w.z, 0.) + max(w.w, 0.);
    if (total <= 0.) return 1.;

    float2 noise = stNoise();
    float pick = frac(noise.x * 7. + noise.y) * total;
    int index = 3;
    float acc = 0;
    for (int i = 0; i < 4; ++i)
    {
        acc += max(w[i], 0.);
        if (pick < acc)
        {
            index = i;
            break;
        }
    }
    float shadow = chooseCascade(index, pos, n, sine, light, noise);
    if (index == 3)
    {
        shadow += max((d + shadow_clip.z) / (shadow_clip.z - shadow_clip.w) * 2. - 1., 0.) / max(w.w, .01);
    }
    return lerp(1., clamp(shadow, 0., 1.), primary_shadow_strength);
}

// Projectors shade independently. The unoccupied light-map channels are white.
float sampleSpotShadow(float3 pos, float3 norm, int index, float2 screen)
{
    return 1.;
}

[shader("fragment")]
float3 checkDirectional(float3 p : TEXCOORD0, float3 n : TEXCOORD1, float2 uv : TEXCOORD2) : SV_Target
{
    return float3(sampleDirectionalShadow(p, n, uv), sampleProjectorShadow(p, n, uv),
                  sampleSpotShadow(p, n, 0, uv));
}
