// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file class1/deferred/genbrdflut.glsl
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

/*  Taken from Sascha Willem's Vulkan GLTF refernce implementation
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

[shader("vertex")]
float4 genbrdflutV(float3 position : POSITION, out float2 vary_uv : TEXCOORD0) : SV_Position
{
    vary_uv = position.xy * 0.5 + 0.5;
    return float4(position, 1);
}

static const uint count = 1024;

float2 hammersley(uint index)
{
    return float2(float(index) / float(count), float(reversebits(index)) * 2.3283064365386963e-10);
}

float3 sampleGGX(float2 xi, float roughness)
{
    // Keep the basis transformation before the final normalization. Swizzling
    // the equivalent axes changes the last bit of the accumulated BRDF on GL.
    float3 n = float3(0, 0, 1);
    float3 tangent = normalize(cross(float3(1, 0, 0), n));
    float3 bitangent = normalize(cross(n, tangent));
    float p = 78.233;
    float rotation = frac(sin(p - 3.14 * floor(p / 3.14)) * 43758.5453);
    float angle = 2.0 * 3.1415926536 * xi.x + rotation * 0.1;
    float a = roughness * roughness;
    float z = sqrt((1 - xi.y) / (1 + (a * a - 1) * xi.y));
    float radius = sqrt(1 - z * z);
    return normalize(tangent * (radius * cos(angle)) + bitangent * (radius * sin(angle)) + n * z);
}

float schlick(float cosine, float k)
{
    return cosine / (cosine * (1 - k) + k);
}

[shader("fragment")]
float4 genbrdflutF(float2 vary_uv : TEXCOORD0) : SV_Target
{
    float nv = vary_uv.x;
    float roughness = 1 - vary_uv.y;
    float3 v = float3(sqrt(1 - nv * nv), 0, nv);
    float k = roughness * roughness / 2;
    float2 terms = 0;
    for (uint i = 0; i < count; ++i)
    {
        float3 h = sampleGGX(hammersley(i), roughness);
        float3 l = 2 * dot(v, h) * h - v;
        float nl = max(l.z, 0);
        if (nl > 0)
        {
            float vh = max(dot(v, h), 0);
            float geometry = schlick(nl, k) * schlick(nv, k);
            float visible = geometry * vh / (max(h.z, 0) * nv);
            float fc = pow(1 - vh, 5.0);
            terms += float2((1 - fc) * visible, fc * visible);
        }
    }
    return float4(terms / float(count), 0, 1);
}
