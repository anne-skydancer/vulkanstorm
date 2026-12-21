// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file class2/deferred/reflectionProbeF.glsl
 *
 * $LicenseInfo:firstyear=2022&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2022, Linden Research, Inc.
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
/**
 * @file class3/deferred/reflectionProbeF.glsl
 *
 * $LicenseInfo:firstyear=2022&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2022, Linden Research, Inc.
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

#if ARRAY_PROBES
// Exact std140 layout of LLReflectionMapManager::ProbeData.
cbuffer ReflectionProbes
{
    float4x4 refBox[256];
    float4x4 heroBox;
    float4 refSphere[256];
    float4 refParams[256];
    float4 heroSphere;
    int4 refIndex[256];
    int4 refNeighbor[1024];
    int4 refBucket[256];
    int refmapCount;
    int heroShape;
    int heroMipCount;
    int heroProbeCount;
};
cbuffer ProbeSettings
{
    float3x3 env_mat;
    int cube_snapshot;
    float max_probe_lod;
    int classic_mode;
#if HERO
    float4 clipPlane;
#endif
};

SamplerCubeArray<float4> reflectionProbes, irradianceProbes;
#if HERO
SamplerCubeArray<float4> heroProbes;
#endif
#if SCREEN
Sampler2D<float4> sceneMap;
float screenReflection(int total, float2 uv, float3 p, float3 n, inout float4 value,
                       Sampler2D<float4> frame, float gloss) { __intrinsic_asm "tapScreenSpaceReflection"; }
#endif

// The default cube (index zero) follows all admitted neighbours. It has
// no slot in this list, even when the viewer provides 32 local influences.
struct Selection
{
    int indices[32];
    int count;
    bool automatic;
};

bool acceptProbe(int i, float3 p, inout bool automatic)
{
    if (refIndex[i].w < 0)
    {
        float3 v = mul(float4(p, 1.), refBox[i]).xyz;
        if (any(abs(v) > 1.)) return false;
        automatic = false;
    }
    else
    {
        if (refIndex[i].w == 0 && !automatic) return false;
        float3 delta = p - refSphere[i].xyz;
        float radius = refSphere[i].w;
        if (dot(delta, delta) > radius * radius) return false;
    }
    return true;
}

Selection selectProbes(float3 p, bool water)
{
    Selection selected;
    selected.count = 0;
    selected.automatic = !water;
#if LOCAL
    int bucket = clamp(int(floor(-p.z)), 0, 255);
    int start = clamp(refBucket[bucket].x, 1, refmapCount + 1);
    for (int i = start; i < refmapCount; ++i)
    {
        if (!acceptProbe(i, p, selected.automatic)) continue;
        selected.indices[selected.count++] = i;
        if (selected.count == 32) break;
        int offset = refIndex[i].y;
        if (offset != -1)
        {
            for (int j = 0; j < refIndex[i].z; ++j)
            {
                int index = refNeighbor[offset + j / 4][j % 4];
                if (!acceptProbe(index, p, selected.automatic)) continue;
                selected.indices[selected.count++] = index;
                if (selected.count == 32) break;
            }
            break;
        }
    }
#else
    // At level zero the common prepass contributes the default even
    // for water, before water adds its own default.
    if (water) selected.indices[selected.count++] = 0;
#endif
    if (water) selected.automatic = true;
    return selected;
}

float sphereWeight(float3 p, float3 centre, float r, float fade, out float dw)
{
    float halfR = r * .5;
    float d = max(length(p - centre), .001);
    float attenuation = 1. - max(d - halfR, 0.) / max(r - halfR, .001);
    float weight = (1. / d) * fade;
    dw = attenuation * weight * max(r, 1.) * 4.;
    return weight * attenuation;
}

float3 boxHit(float3 p, float3 dir, float4x4 box, out float depth, float scale)
{
    float3 ray = mul(dir, float3x3(box));
    float3 local = mul(float4(p, 1.), box).xyz;
    depth = 1. - max(max(abs(local.x), abs(local.y)), abs(local.z));
    float3 planes = max((scale - local) / ray, (-scale - local) / ray);
    float t = min(planes.x, min(planes.y, planes.z));
    return p + dir * t;
}

float3 sphereHit(float3 p, float3 dir, float3 centre, float r2)
{
    float3 delta = centre - p;
    float t = dot(delta, dir);
    float d2 = dot(delta, delta) - t * t;
    return p + dir * (t + sqrt(r2 - d2));
}

float3 probeValue(int i, float3 p, float3 dir, float level, float3 ambient,
                  bool diffuse, out float w, out float dw)
{
    float4 sphere = refSphere[i];
    float3 hit;
    if (refIndex[i].w < 0)
    {
        float depth;
        hit = boxHit(p, dir, refBox[i], depth, diffuse ? 3. : 1.);
        w = max(depth, .001);
        // A manual box takes precedence over automatic probes. When water
        // also requests the default cube this is a full manual contribution.
        dw = 1.;
    }
    else
    {
        float r2 = refIndex[i].w < 1 ? 4096. * 4096. : sphere.w * sphere.w;
        hit = sphereHit(p, dir, sphere.xyz, r2);
        w = sphereWeight(p, sphere.xyz, sphere.w, refParams[i].z, dw);
    }
    float3 ray = mul(hit - sphere.xyz, env_mat);
    float4 uv = float4(ray, float(refIndex[i].x));
    if (diffuse)
    {
        float gain = refParams[i].x;
        float3 value = irradianceProbes.SampleLevel(uv, 0.).rgb * gain;
        return lerp(ambient, value, min(gain, 1.));
    }
    return reflectionProbes.SampleLevel(uv, level).rgb * refParams[i].y;
}

// Read the completed weighted terms before interpolation. Inlining their
// normalization into lerp contracts the two operations on NVIDIA.
void mixManual(inout float3 terms[2], float fade)
{
    terms[1] = lerp(terms[0], terms[1], min(fade, 1.));
}

float3 gatherProbes(Selection selected, float3 p, float3 dir, float level, float3 ambient, bool diffuse)
{
    float weights[2] = {0., 0.};
    float fades[2] = {0., 0.};
    float3 terms[2] = {float3(0.), float3(0.)};
    int count = selected.count + (selected.automatic ? 1 : 0);
    for (int j = 0; j < count; ++j)
    {
        int i = 0;
        if (j < selected.count) i = selected.indices[j];
        int group = clamp(abs(refIndex[i].w), 0, 1);
        if (group == 0 && !selected.automatic) continue;
        float w, dw;
        float3 value = probeValue(i, p, dir, level, ambient, diffuse, w, dw);
        terms[group] += value * w;
        weights[group] += w;
        fades[group] += dw;
    }
    bool haveDefault = selected.automatic && weights[0] > 0.;
    if (haveDefault)
    {
        terms[0] *= 1. / weights[0];
        if (weights[1] > 0.)
        {
            terms[1] *= 1. / weights[1];
            mixManual(terms, fades[1]);
            terms[0] = 0.;
        }
    }
    else if (weights[1] > 0.)
    {
        terms[1] *= 1. / weights[1];
        terms[0] = 0.;
    }
    return terms[1] + terms[0];
}

void hero(inout float3 gloss, float3 p, float3 n, float smooth)
{
#if HERO
    float clip = dot(p, clipPlane.xyz) + clipPlane.w;
    float w;
    if (heroShape < 1)
    {
        float depth;
        boxHit(p, n, heroBox, depth, 1.);
        w = max(depth, 0.);
    }
    else
    {
        float dw;
        w = sphereWeight(p, heroSphere.xyz, heroSphere.w, 1., dw);
    }
    clip = clamp((clip * .95 + .05) * 10., 0., 1.);
    w = clamp(w * 10. * clip, 0., 1.);
    w = lerp(0., w, clamp(smooth - .75, 0., 1.) * 4.);
    float3 ray = mul(reflect(p, n), env_mat);
    float level = (1. - smooth) * float(heroMipCount);
    gloss = lerp(gloss, heroProbes.SampleLevel(float4(ray, 0.), level).xyz, w);
#endif
}

#if SCREEN
float4 screenTap(float2 uv, float3 p, float3 n, float smooth, bool transparent)
{
    __requirePrelude("float tapScreenSpaceReflection(int, vec2, vec3, vec3, inout vec4, sampler2D, float);");
    float4 ssr = 0.;
    if (transparent)
    {
        screenReflection(1, uv, p, n, ssr, sceneMap, 1.);
        ssr.a *= smooth;
    }
    else screenReflection(1, uv, p, n, ssr, sceneMap, smooth);
    return ssr;
}
#endif

void readProbes(Selection selected, inout float3 diffuse, inout float3 gloss, float2 uv,
                float3 p, float3 n, float smooth, bool transparent, float3 ambient)
{
    diffuse = ambient;
    if (classic_mode == 0) diffuse = gatherProbes(selected, p, n, 0., ambient, true);
    float level = (1. - smooth) * max_probe_lod;
    gloss = gatherProbes(selected, p, normalize(reflect(p, n)), level, ambient, false);
#if SCREEN
    if (cube_snapshot != 1 && smooth >= .9)
    {
        float4 ssr = screenTap(uv, p, n, smooth, transparent);
        gloss = lerp(gloss, ssr.rgb, ssr.a);
    }
#endif
    hero(gloss, p, n, smooth);
}

void sampleReflectionProbes(inout float3 diffuse, inout float3 gloss, float2 uv, float3 p,
                            float3 n, float smooth, bool transparent, float3 ambient)
{
    readProbes(selectProbes(p, false), diffuse, gloss, uv, p, n, smooth, transparent, ambient);
}

void sampleReflectionProbesWater(inout float3 diffuse, inout float3 gloss, float2 uv,
                                 float3 p, float3 n, float smooth, float3 ambient)
{
    readProbes(selectProbes(p, true), diffuse, gloss, uv, p, n, smooth, false, ambient);
}

void sampleReflectionProbesLegacy(inout float3 diffuse, inout float3 gloss, inout float3 environment,
                                  float2 uv, float3 p, float3 n, float smooth, float strength,
                                  bool transparent, float3 ambient)
{
    Selection selected = selectProbes(p, false);
    float3 ray = normalize(reflect(p, n));
    diffuse = ambient;
    if (classic_mode == 0) diffuse = gatherProbes(selected, p, n, 0., ambient, true);
    if (smooth > 0.)
        gloss = gatherProbes(selected, p, ray, (1. - smooth) * max_probe_lod, ambient, false);
    if (strength > 0.) environment = gatherProbes(selected, p, ray, 0., ambient, false);
#if SCREEN
    if (cube_snapshot != 1)
    {
        float4 ssr = screenTap(uv, p, n, smooth, transparent);
        gloss = lerp(gloss, ssr.rgb, ssr.a);
        environment = lerp(environment, ssr.rgb, ssr.a);
    }
#endif
    hero(gloss, p, n, smooth);
    hero(environment, p, n, 1.);
    gloss = clamp(gloss, 0., 10.);
}

// Keep the initial gain before the Fresnel calculation as in the original.
// Combining both factors in one expression changes rounding on Mesa.
void scaleGloss(inout float3 gloss) { gloss *= .5; }

void applyGlossEnv(inout float3 colour, float3 gloss, float4 spec, float3 p, float3 n)
{
    scaleGloss(gloss);
    float fresnel = clamp(1. + dot(normalize(p), n), .3, 1.);
    fresnel *= fresnel;
    fresnel *= spec.a;
    gloss *= spec.rgb * fresnel;
    gloss *= 1. - colour;
    colour += gloss * .5;
}

void applyLegacyEnv(inout float3 colour, float3 env, float4 spec, float3 p, float3 n, float strength)
{
    float fresnel = 1. + dot(normalize(p), n);
    fresnel *= fresnel;
    fresnel = min(fresnel + strength, 1.);
    env *= strength * fresnel;
    colour = lerp(colour, env * .5, strength);
}

// Independent overlay for the viewer's probe visualizer.
void debugSphere(float3 ray, float depth, float4 sphere, inout float4 value)
{
    float t = dot(sphere.xyz, ray);
    float d2 = dot(sphere.xyz, sphere.xyz) - t * t;
    float radius2 = sphere.w * sphere.w;
    if (d2 > radius2) return;
    float halfChord = sqrt(radius2 - d2);
    float distance[2] = {t - halfChord, t + halfChord};
    for (int j = 0; j < 2; ++j)
    {
        if (distance[j] > 0.)
        {
            if (distance[j] > depth)
            {
                float w = .125 / ((distance[j] - depth) * .125 + 1.);
                value += float4(0., 0., w, w) * (1. - min(value.a, 1.));
            }
            else value += float4(.25, .25, 0., .25) * (1. - min(value.a, 1.));
        }
    }
}

void debugEdge(float3 origin, float3 p, float3 dir, float t, inout float4 value)
{
    float3 delta = (origin + dir * t) - origin;
    float3 relative = p - origin;
    bool behind = dot(delta, delta) > dot(relative, relative);
    if (behind)
    {
        float w = .125 / ((length(delta) - length(relative)) * .5 + 1.);
        value += float4(0., 0., w, w) * (1. - min(value.a, 1.));
    }
    else value += float4(.25, .25, 0., .25) * (1. - min(value.a, 1.));
}

void debugBox(float3 p, float4x4 box, inout float4 value)
{
    float3 origin = mul(float4(0., 0., 0., 1.), box).xyz;
    p = mul(float4(p, 1.), box).xyz;
    float3 ray = normalize(p - origin);
    float3 m = 1. / ray;
    float3 v = m * origin;
    float3 a = -v - abs(m);
    float3 b = -v + abs(m);
    float first = max(max(a.x, a.y), a.z);
    float last = min(min(b.x, b.y), b.z);
    if (first > last || last < 0.) return;
    debugEdge(origin, p, ray, first < 0. ? last : first, value);
    if (first > 0.) debugEdge(origin, p, ray, last, value);
}

float4 sampleReflectionProbesDebug(float3 p)
{
    float4 value = 0.;
    float3 ray = normalize(p);
    float depth = length(p);
    for (int i = 1; i < refmapCount; ++i)
    {
        if (refIndex[i].w < 0) debugBox(p, refBox[i], value);
        else if (refIndex[i].w > 0) debugSphere(ray, depth, refSphere[i], value);
    }
    return value;
}
#else
cbuffer ProbeFallback
{
    float reflection_probe_ambiance;
    float3x3 env_mat;
};
SamplerCube<float4> environmentMap;
float3 linearColour(float3 v) { __intrinsic_asm "srgb_to_linear"; }
float3 srgbColour(float3 v) { __intrinsic_asm "linear_to_srgb"; }

float3 environment(float3 p, float3 n)
{
    float3 ray = mul(normalize(reflect(p, n)), env_mat);
    return environmentMap.Sample(ray).rgb;
}

void sampleReflectionProbes(inout float3 diffuse, inout float3 gloss,
                            float2 uv, float3 p, float3 n, float smooth, bool transparent, float3 ambient)
{
    __requirePrelude("vec3 srgb_to_linear(vec3);");
    diffuse = lerp(diffuse, float3(reflection_probe_ambiance * .25), reflection_probe_ambiance);
    gloss = linearColour(environment(p, n));
}

void sampleReflectionProbesWater(inout float3 diffuse, inout float3 gloss,
                                 float2 uv, float3 p, float3 n, float smooth, float3 ambient)
{
    sampleReflectionProbes(diffuse, gloss, uv, p, n, smooth, false, ambient);
}

void sampleReflectionProbesLegacy(inout float3 diffuse, inout float3 gloss, inout float3 legacy,
                                  float2 uv, float3 p, float3 n, float smooth, float strength,
                                  bool transparent, float3 ambient)
{
    diffuse = lerp(diffuse, float3(reflection_probe_ambiance * .25), reflection_probe_ambiance);
    legacy = environment(p, n);
    gloss = legacy;
}

void applyGlossEnv(inout float3 colour, float3 gloss, float4 spec, float3 p, float3 n) {}

void applyLegacyEnv(inout float3 colour, float3 env, float4 spec, float3 p, float3 n, float strength)
{
    __requirePrelude("vec3 linear_to_srgb(vec3);");
    colour = linearColour(lerp(srgbColour(colour), env * 2., strength));
}

float4 sampleReflectionProbesDebug(float3 p) { return 0.; }
#endif

[shader("fragment")]
float4 checkProbes(float2 uv : TEXCOORD0, float3 p : TEXCOORD1, float3 n : TEXCOORD2) : SV_Target
{
    float3 a = 0., g = 0., e = 0.;
    sampleReflectionProbes(a, g, uv, p, n, uv.x, true, p);
    float3 result = a + g;
    sampleReflectionProbesWater(a, g, uv, p, n, uv.y, p);
    result += a + g;
    sampleReflectionProbesLegacy(a, g, e, uv, p, n, uv.x, uv.y, false, p);
    applyGlossEnv(result, g, float4(p, uv.x), p, n);
    applyLegacyEnv(result, e, float4(p, uv.y), p, n, uv.x);
    return float4(result + a, 1.) + sampleReflectionProbesDebug(p);
}
