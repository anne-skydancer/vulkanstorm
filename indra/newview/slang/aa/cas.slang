// SPDX-License-Identifier: GPL-3.0-or-later
// Upstream notices for the algorithm adapted below.
/**
 * @file CASF.glsl
 *
 * $LicenseInfo:firstyear=2024&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2024, Linden Research, Inc.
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
// FidelityFX Super Resolution Sample
//
// Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files(the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and / or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions :
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.
//------------------------------------------------------------------------------------------------------------------------------
// MIT LICENSE
// ===========
// Copyright (c) 2014 Michal Drobot (for concepts used in "FLOAT APPROXIMATIONS").
// -----------
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation
// files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy,
// modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
// Software is furnished to do so, subject to the following conditions:
// -----------
// The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
// Software.
// -----------
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
// WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE AUTHORS OR
// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
// ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
//------------------------------------------------------------------------------------------------------------------------------
//                                 [CAS] FIDELITY FX - CONSTRAST ADAPTIVE SHARPENING 1.20190610
//
//==============================================================================================================================
// LICENSE
// =======
// Copyright (c) 2017-2019 Advanced Micro Devices, Inc. All rights reserved.
// -------
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation
// files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy,
// modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
// Software is furnished to do so, subject to the following conditions:
// -------
// The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
// Software.
// -------
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
// WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE AUTHORS OR
// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
// ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
//------------------------------------------------------------------------------------------------------------------------------
// End upstream notices.
#include "../post/color.slang"

// Only the non-scaling, high-quality RGB sharpening path is used by the viewer.
struct Sharpen
{
    uint4 cas_param_1;
    float2 out_screen_res;
    float gamma;
};
[[vk::binding(0, 0)]] ConstantBuffer<Sharpen> sharpen;
[[vk::binding(1, 0)]] Sampler2D<float4> diffuseRect;

float3 loadColor(int2 pixel)
{
    return diffuseRect.Load(int3(pixel, 0)).rgb;
}

[shader("fragment")]
float4 CASF(float2 vary_fragcoord : TEXCOORD0) : SV_Target
{
    int2 p = int2(uint2(vary_fragcoord * sharpen.out_screen_res));
    float3 a = loadColor(p + int2(-1, -1));
    float3 b = loadColor(p + int2( 0, -1));
    float3 c = loadColor(p + int2( 1, -1));
    float3 d = loadColor(p + int2(-1,  0));
    float3 e = loadColor(p);
    float3 f = loadColor(p + int2( 1,  0));
    float3 g = loadColor(p + int2(-1,  1));
    float3 h = loadColor(p + int2( 0,  1));
    float3 i = loadColor(p + int2( 1,  1));

    float3 low = min(min(d, min(e, f)), min(b, h));
    float3 high = max(max(d, max(e, f)), max(b, h));
    low += min(min(low, min(a, c)), min(g, i));
    high += max(max(high, max(a, c)), max(g, i));
    // Keep FidelityFX's low-precision reciprocal and root approximations.
    float3 reciprocal = asfloat(0x7ef07ebbu - asuint(high));
    float3 amplitude = clamp(min(low, 2.0 - high) * reciprocal, 0, 1);
    float3 gain = asfloat((asuint(amplitude) >> 1u) + 0x1fbc4639u);
    float3 weight = gain * asfloat(sharpen.cas_param_1.x);
    float3 denominator = 1.0 + 4.0 * weight;
    float3 estimate = asfloat(0x7ef19fffu - asuint(denominator));
    float3 inverse = estimate * (-estimate * denominator + 2.0);
    float3 value = (b * weight + d * weight + f * weight + h * weight + e) * inverse;
    float3 display = linear_to_srgb(clamp(value, 0, 1));
#ifdef LEGACY_GAMMA
    display = 1.0 - pow(1.0 - clamp(display, 0, 1), sharpen.gamma);
#endif
    return float4(display, diffuseRect.Sample(vary_fragcoord).a);
}
