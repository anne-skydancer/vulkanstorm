// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file class3\deferred\pointLightF.glsl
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
#include "direct.slang"

[shader("fragment")]
float4 pointLight(float4 vary_fragcoord : TEXCOORD0, float3 trans_center : TEXCOORD1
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
#elif SCALAR
    float radius = size;
    float3 radiance = color;
    float decay = falloff;
#else
    float radius = abs(size);
    float3 radiance = color;
    float decay = falloff;
    int shadowIndex = proj_shadow_idx;
#endif
    float2 tc = screenCoord(vary_fragcoord);
    float3 pos = readPosition(tc).xyz;
    GBufferInfo gb = surfaceAt(tc);
    float3 n = gb.normal;
    float3 lv = trans_center - pos;
    float3 h, l, v = -normalize(pos);
    float nh, nl, nv, vh, dist;
    halfVectors(lv, n, v, h, l, nh, nl, nv, vh, dist);
    if (dist >= radius) discard;
    float weight = attenuation(dist / radius, decay);

    float3 result;
    if (hasPBR(gb.gbufferFlag))
    {
        // Keep the geometric facing test below independent of the BRDF's
        // clamped incidence, which is an output parameter of pbrPunctual.
        float incidence = 0;
        float3 intensity = weight * radiance * 3.25;
        result = intensity * pbrTerm(gb.albedo.rgb, gb.specular, n, v, normalize(lv), incidence);
    }
    else
    {
        if (nl < 0) discard;
        float3 diffuse = toLinear(gb.albedo.rgb);
        float3 specular = toLinear(gb.specular.rgb);
        result = radiance * (nl * weight) * diffuse;
        if (gb.specular.a > 0 && nh > 0)
        {
            float lit = min(nl * 6, 1.) * weight;
            float amount = highlight(nh, nl, nv, vh, gb.specular.a);
            result += lit * amount * radiance * specular;
        }
        if (dot(result, result) <= 0) discard;
    }
#if !SCALAR
    if (shadowIndex >= 0 && nl > 0) result *= shadowAt(pos, n, tc);
#endif
    return float4(max(result * (classic_mode > 0 ? .9 : 1.), 0.), 0);
}
