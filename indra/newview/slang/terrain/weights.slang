// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file class1\deferred\pbrterrainUtilF.glsl
 *
 * $LicenseInfo:firstyear=2023&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2023, Linden Research, Inc.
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
 * Triplanar mapping implementation adapted from Inigo Quilez' example shader,
 * MIT license.
 * https://www.shadertoy.com/view/MtsGWH
 * Copyright © 2015 Inigo Quilez
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to
 * deal in the Software without restriction, including without limitation the
 * rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
 * sell copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions: The above copyright
 * notice and this permission notice shall be included in all copies or
 * substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS IS",
 * WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED
 * TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 * NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE
 * LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
 * CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
 * SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */

struct TerrainMix
{
    float4 weight;
    int type;
};

int usage(float4 weights)
{
    int4 active = max(int4(0), int4(ceil(weights)));
    return (active.x << 3) | (active.y << 4) | (active.z << 5) | (active.w << 6);
}

void trimWeights(float4 w, out TerrainMix result)
{
    result.type = usage(w);
    result.weight = w * float4(max(int4(0), int4(ceil(w))));
}

TerrainMix get_terrain_mix_weights(float x, float y, float z)
{
    float4 lo = lerp(float4(0,0,0,1), float4(0,0,1,0), y);
    float4 hi = lerp(float4(0,1,0,0), float4(1,0,0,0), x);
    float4 w = lerp(lo, hi, z) - .1;
    TerrainMix result;
    trimWeights(w, result);
    result.weight /= result.weight.x + result.weight.y + result.weight.z + result.weight.w;
    return result;
}

float4 terrainRamp(float3 opacity)
{
    return get_terrain_mix_weights(opacity.x, opacity.y, opacity.z).weight;
}

float4 terrainPaint(float3 paint)
{
    paint = max(0., paint);
    paint /= max(1., paint.x + paint.y + paint.z);
    return float4(1. - (paint.x + paint.y + paint.z), paint);
}

float terrainThreshold(float4 weights, float4 values)
{
    return weights.x * values.x + weights.y * values.y + weights.z * values.z + weights.w * values.w;
}

// This setting belongs to the utility object, not the terrain fragment.
float sharpness() { __intrinsic_asm "(TERRAIN_TRIPLANAR_BLEND_FACTOR)"; }
float3 terrainAxes(float3 n)
{
    float3 axes = pow(abs(n), float3(sharpness()));
    axes /= axes.x + axes.y + axes.z;
    // Both the axis mask and the relative weights use the same signed cutoff.
    float3 signedWeight = axes - .01;
    float3 active = max(float3(0.), signedWeight);
    float3 used = max(float3(0.), float3(sign(signedWeight)));
    return (active / (active.x + active.y + active.z)) * used;
}

[shader("fragment")]
float4 checkTerrain(float3 n : TEXCOORD0, float4 v : TEXCOORD1) : SV_Target
{
    return float4(terrainAxes(n), terrainThreshold(terrainRamp(n), v)) + terrainPaint(n);
}
