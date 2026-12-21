// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file class3\deferred\multiPointLightF.glsl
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
#define MULTIPLE 1
#include "direct.slang"

int lightCount() { __intrinsic_asm "(LIGHT_COUNT)"; }

[shader("fragment")]
float4 manyPoints(float4 vary_fragcoord : TEXCOORD0) : SV_Target
{
    directInterface();
    float2 tc = screenCoord(vary_fragcoord);
    float3 pos = readPosition(tc).xyz;
    if (pos.z < far_z) discard;

    GBufferInfo gb = surfaceAt(tc);
    float3 n = gb.normal;
    float3 v = -normalize(pos);
    float4 spec = gb.specular;
    float3 result = 0;
    if (hasPBR(gb.gbufferFlag))
    {
        for (int i = 0; i < lightCount(); ++i)
        {
            float3 lv = light[i].xyz - pos;
            float distance = length(lv);
            float dist = distance / light[i].w;
            if (dist <= 1.)
            {
                lv /= distance;
                float weight = attenuation(dist, light_col[i].w);
                float3 intensity = weight * light_col[i].rgb * 3.25;
                float incidence = 0;
                result += intensity * pbrTerm(gb.albedo.rgb, spec, n, v, lv, incidence);
            }
        }
    }
    else
    {
        float3 diffuse = toLinear(gb.albedo.rgb);
        spec.rgb = toLinear(spec.rgb);
        for (int i = 0; i < lightCount(); ++i)
        {
            float3 lv = light[i].xyz - pos;
            float dist = length(lv) / light[i].w;
            if (dist <= 1. && dot(n, lv) > 0)
            {
                float3 h, l;
                float nh, nl, nv, vh, distance;
                halfVectors(lv, n, v, h, l, nh, nl, nv, vh, distance);
                float weight = attenuation(dist, light_col[i].w);
                float3 radiance = light_col[i].rgb;
                float3 c = radiance * (nl * weight) * diffuse;
                if (spec.a > 0 && nh > 0)
                {
                    float lit = min(nl * 6., 1.) * weight;
                    c += lit * highlight(nh, nl, nv, vh, spec.a) * radiance * spec.rgb;
                }
                result += c;
            }
        }
    }
    return float4(max(result * (classic_mode > 0 ? .9 : 1.), 0.), 0);
}
