// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file class3\deferred\spotLightF.glsl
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
 * @file class1/deferred/deferredUtil.glsl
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
/*  Parts of this file are taken from Sascha Willem's Vulkan GLTF refernce implementation
MIT License

Copyright (c) 2018 Sascha Willems

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
#define PROJECTOR 1
#include "direct.slang"

// The screen pass receives the eye-space centre directly. A volume pass
// receives it from the view transform in the vertex program.
bool screenPass()
{
    __requirePrelude("#ifdef MULTI_SPOTLIGHT\n#define LAMP_SCREEN_PASS true\n#else\n#define LAMP_SCREEN_PASS false\n#endif");
    __intrinsic_asm "(LAMP_SCREEN_PASS)";
}

bool forceShadow()
{
    __requirePrelude("#ifdef PROJECTOR_SHADOW_NO_FACING_SKIP\n#define LAMP_ALL_FACES true\n#else\n#define LAMP_ALL_FACES false\n#endif");
    __intrinsic_asm "(LAMP_ALL_FACES)";
}

Sampler2D projectionMap;
#if !PACKET && !POOL
Sampler2D lightMap;
#endif

bool inside(float2 uv)
{
    return all(uv > 0) && all(uv < 1);
}

float4 projected(float2 uv, float lod)
{
    float4 sample = projectionMap.SampleLevel(uv, lod);
    sample.rgb = toLinear(sample.rgb);
    return sample;
}

float4 masked(float2 uv, float lod, float maximum, bool specular)
{
    float2 margin = .5 - abs(uv - .5);
    float d = min(margin.x, margin.y);
    if (specular) d *= min(1., d * (maximum - lod));
    float edge = .25 * min(lod / (maximum * .5), 1.);
    return projected(uv, lod) * clamp(d / edge, 0., 1.);
}

float3 projectedDiffuse(float3 radiance, float2 uv, float distance, float focus, float range, float maximum)
{
    float lod = clamp((distance - focus) / range, 0., 1.) * maximum;
    float4 lit = masked(uv, lod, maximum, false);
    return radiance * lit.rgb * lit.a;
}

float3 projectedAmbient(float3 radiance, float2 uv, float maximum, float ambience,
                        float strength, float weight, float lit, float nl)
{
    float2 offset = uv - .5;
    float4 tint = projected(uv, maximum);
    tint *= min(clamp((.25 - dot(offset, offset)) / .25, 0., 1.), 1.);
    strength += ambience;
    strength += (nl * nl * .5 + .5) * ambience;
    strength = min(strength * weight, 1. - lit);
    return strength * radiance * (tint.rgb * tint.a);
}

#if PACKET
// Preserve the brightness adjustment before the projector mask and BRDF.
void scaleAmbient(inout float3 amb) { amb *= 3.25; }

[ForceInline]
#endif
float3 vignette(float2 uv, float3 shadow)
{
#if PACKET || POOL
    float2 edge = smoothstep(0., .15, uv) * (1. - smoothstep(.85, 1., uv));
    return shadow * edge.x * edge.y;
#else
    // Legacy has no projector-pool vignette or ambient shadow term.
    return 1.;
#endif
}

[shader("fragment")]
float4 projector(float4 vary_fragcoord : TEXCOORD0
#if !FULLSCREEN
                 , float3 trans_center : TEXCOORD1
#endif
#if PACKET
                 , nointerpolation int lampOffset : TEXCOORD2
#endif
                 ) : SV_Target
{
    directInterface();
#if PACKET
    float radius = abs(lampData[lampOffset].w);
    float3 radiance = lampData[lampOffset + 1].rgb;
    float decay = lampData[lampOffset + 1].w;
    int shadowIndex = int(lampData[lampOffset + 2].y) - 1;
    float4x4 projection = float4x4(lampData[lampOffset + 32], lampData[lampOffset + 33],
                                   lampData[lampOffset + 34], lampData[lampOffset + 35]);
    float3 plane = lampData[lampOffset + 36].xyz;
    float3 axis = lampData[lampOffset + 37].xyz;
    float focus = lampData[lampOffset + 37].w;
    float3 origin = lampData[lampOffset + 38].xyz;
    float range = lampData[lampOffset + 38].w;
    float maximum = lampData[lampOffset + 39].x;
    float ambience = lampData[lampOffset + 39].y;
    float3 lightCenter = screenPass() ? lampData[lampOffset].xyz : trans_center;
#else
    float radius = size;
    float3 radiance = color;
    float decay = falloff;
    int shadowIndex = proj_shadow_idx;
    float4x4 projection = proj_mat;
    float3 plane = proj_p;
    float3 axis = proj_n;
    float focus = proj_focus;
    float3 origin = proj_origin;
    float range = proj_range;
    float maximum = proj_lod;
    float ambience = proj_ambiance;
#if FULLSCREEN
    float3 lightCenter = center;
#else
    float3 lightCenter = trans_center;
#endif
#endif

    float2 tc = screenCoord(vary_fragcoord);
    float3 pos = readPosition(tc).xyz;
    float3 toCenter = lightCenter - pos;
    float dist = length(toCenter);
    if (dist >= radius) discard;
    float axial = -dot(toCenter, axis);
    float4 clip = mul(float4(pos, 1), projection);
    if (clip.z < 0) discard;
    float3 q = clip.xyz / clip.w;
    Visibility shadow = 1.;
#if PACKET || POOL
    float weight = attenuation(dist / radius, decay);
    if (weight <= 0.) discard;
#else
    if (shadowIndex >= 0)
    {
        float4 mask = lightMap.Sample(tc);
        shadow = shadowIndex == 0 ? mask.b : mask.a;
        shadow = clamp(shadow + shadow_fade, 0., 1.);
    }
#endif
    GBufferInfo gb = surfaceAt(tc);
    float3 n = gb.normal;
    float3 lv = origin - pos;
    bool pbr = hasPBR(gb.gbufferFlag);
#if PACKET || POOL
    if (shadowIndex >= 0 && inside(q.xy) &&
        (forceShadow() || dot(n, lv) > 0 || gb.envIntensity > 0 || (ambience > 0 && !pbr)))
    {
        shadow = shadowAt(pos, n, tc);
    }
#else
    float weight = attenuation(dist / radius, decay);
    if (weight <= 0.) discard;
#endif

    float3 h, l, v = -normalize(pos);
    float nh, nl, nv, vh, lightDist;
    halfVectors(lv, n, v, h, l, nh, nl, nv, vh, lightDist);
    float4 spec = gb.specular;
    float3 result = 0;
    float strength = 0;
    if (pbr)
    {
        if (inside(q.xy))
        {
            lv = normalize(lv);
            if (nl > 0.)
            {
                strength += (nl * .5 + .5) * ambience;
                float3 d = projectedDiffuse(radiance, q.xy, axial, focus, range, maximum);
                float3 intensity = weight * d * 3.25 * shadow;
                result += intensity * pbrTerm(gb.albedo.rgb, spec, n, v, normalize(lv), nl);
            }
#if PACKET
            float3 amb = projectedAmbient(radiance, q.xy, maximum, ambience, strength, weight, 0., nl);
            scaleAmbient(amb);
            float3 response = pbrTerm(gb.albedo.rgb, spec, n, v, normalize(lv), nl);
            result += amb * vignette(q.xy, shadow) * response;
#else
            float3 amb = projectedAmbient(radiance, q.xy, maximum, ambience, strength, weight, 0., nl) * 3.25;
            result += amb * vignette(q.xy, shadow) * pbrTerm(gb.albedo.rgb, spec, n, v, normalize(lv), nl);
#endif
        }
    }
    else
    {
        float3 diffuse = toLinear(gb.albedo.rgb);
        spec.rgb = toLinear(spec.rgb);
        float3 d = 0;
        if (q.z > 0 && inside(q.xy))
        {
            float lit = 0;
            if (nl > 0)
            {
                lit = nl * weight;
                d = projectedDiffuse(radiance, q.xy, axial, focus, range, maximum);
                result = d * lit * diffuse * shadow;
                strength += (nl * .5 + .5) * ambience;
            }
            float3 amb = projectedAmbient(radiance, q.xy, maximum, ambience, strength, weight, lit, nl);
            result += diffuse * amb * vignette(q.xy, shadow) * max(dot(-normalize(lv), n), 0.);
        }
        if (spec.a > 0 && nh > 0)
        {
            d *= min(nl * 6., 1.) * weight;
            float amount = highlight(nh, nl, nv, vh, spec.a);
            result += clamp(d * amount * spec.rgb * shadow, 0., 1.);
        }
        if (gb.envIntensity > 0)
        {
            float3 ray = reflect(normalize(pos), n);
            float ds = dot(ray, axis);
            if (ds < 0)
            {
                float3 hit = pos + ray * dot(plane - pos, axis) / ds;
                float4 reflected = mul(float4(hit, 1), projection);
                if (reflected.z > 0)
                {
                    float2 uv = reflected.xy / reflected.w;
                    if (inside(uv))
                    {
                        float lod = (1 - spec.a) * (maximum * .6);
                        result += radiance * masked(uv, lod, maximum, true).rgb * shadow * gb.envIntensity;
                    }
                }
            }
        }
    }
    return float4(max(result, 0.) * (classic_mode > 0 ? .9 : 1.), 0);
}
