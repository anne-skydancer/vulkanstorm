// SPDX-License-Identifier: GPL-3.0-or-later
// Upstream notices for the algorithm adapted below.
/**
 * @file fxaaF.glsl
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
/*============================================================================


                    NVIDIA FXAA 3.11 by TIMOTHY LOTTES


------------------------------------------------------------------------------
COPYRIGHT (C) 2010, 2011 NVIDIA CORPORATION. ALL RIGHTS RESERVED.
------------------------------------------------------------------------------
TO THE MAXIMUM EXTENT PERMITTED BY APPLICABLE LAW, THIS SOFTWARE IS PROVIDED
*AS IS* AND NVIDIA AND ITS SUPPLIERS DISCLAIM ALL WARRANTIES, EITHER EXPRESS
OR IMPLIED, INCLUDING, BUT NOT LIMITED TO, IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE. IN NO EVENT SHALL NVIDIA
OR ITS SUPPLIERS BE LIABLE FOR ANY SPECIAL, INCIDENTAL, INDIRECT, OR
CONSEQUENTIAL DAMAGES WHATSOEVER (INCLUDING, WITHOUT LIMITATION, DAMAGES FOR
LOSS OF BUSINESS PROFITS, BUSINESS INTERRUPTION, LOSS OF BUSINESS INFORMATION,
OR ANY OTHER PECUNIARY LOSS) ARISING OUT OF THE USE OF OR INABILITY TO USE
THIS SOFTWARE, EVEN IF NVIDIA HAS BEEN ADVISED OF THE POSSIBILITY OF SUCH
DAMAGES.
*/
// End upstream notices.

// FXAA 3.11 PC quality path. Preserve the final unsampled search extension.
#if QUALITY == 12
static const int count = 5;
static const float steps[count] = {1, 1.5, 2, 4, 12};
#elif QUALITY == 23
static const int count = 6;
static const float steps[count] = {1, 1.5, 2, 2, 2, 8};
#elif QUALITY == 28
static const int count = 11;
static const float steps[count] = {1, 1.5, 2, 2, 2, 2, 2, 2, 2, 4, 8};
#elif QUALITY == 39
static const int count = 12;
static const float steps[count] = {1, 1, 1, 1, 1, 1.5, 2, 2, 2, 2, 4, 8};
#else
#error Unknown FXAA quality preset
#endif

struct FXAA
{
    float2 rcp_screen_res;
};
[[vk::binding(0, 0)]] ConstantBuffer<FXAA> fxaa;
[[vk::binding(1, 0)]] Sampler2D<float4> diffuseMap;
[[vk::binding(2, 0)]] Sampler2D<float> depthMap;

float4 smoothEdge(float2 uv)
{
    float2 delta = fxaa.rcp_screen_res;
    float4 center = diffuseMap.SampleLevel(uv, 0);
    float4 se = diffuseMap.GatherAlpha(uv);
    float4 nw = diffuseMap.GatherAlpha(uv, int2(-1, -1));
    float low = min(min(nw.z, nw.x), min(se.z, min(se.x, center.a)));
    float high = max(max(nw.z, nw.x), max(se.z, max(se.x, center.a)));
    float range = high - low;
    if (range < max(0.03, high * 0.07)) return center;
    float ne = diffuseMap.SampleLevel(uv, 0, int2(1, -1)).a;
    float sw = diffuseMap.SampleLevel(uv, 0, int2(-1, 1)).a;

    float ns = nw.z + se.x;
    float we = nw.x + se.z;
    float row = abs(-2.0 * nw.x + (nw.w + sw)) +
               (abs(-2.0 * center.a + ns) * 2.0 + abs(-2.0 * se.z + (ne + se.y)));
    float column = abs(-2.0 * se.x + (sw + se.y)) +
                  (abs(-2.0 * center.a + we) * 2.0 + abs(-2.0 * nw.z + (nw.w + ne)));
    bool horizontal = row >= column;
    float2 across = horizontal ? float2(nw.z, se.x) : float2(nw.x, se.z);
    float2 change = abs(across - center.a);
    bool negative = change.x >= change.y;
    float gradient = max(change.x, change.y) * 0.25;
    float midpoint = ((negative ? across.x : across.y) + center.a) * 0.5;
    float width = horizontal ? delta.y : delta.x;
    if (negative) width = -width;
    float2 axis = horizontal ? float2(0, 1) : float2(1, 0);
    float2 stepUV = horizontal ? float2(delta.x, 0) : float2(0, delta.y);
    float2 origin = uv + axis * (width * 0.5);
    float2 left = origin - stepUV * steps[0];
    float2 right = origin + stepUV * steps[0];
    float a = diffuseMap.SampleLevel(left, 0).a - midpoint;
    float b = diffuseMap.SampleLevel(right, 0).a - midpoint;
    $for (i in Range(1, count))
    {
        if (abs(a) < gradient)
        {
            left -= stepUV * steps[i];
            if (i + 1 < count) a = diffuseMap.SampleLevel(left, 0).a - midpoint;
        }
        if (abs(b) < gradient)
        {
            right += stepUV * steps[i];
            if (i + 1 < count) b = diffuseMap.SampleLevel(right, 0).a - midpoint;
        }
    }
    float x = horizontal ? uv.x - left.x : uv.y - left.y;
    float y = horizontal ? right.x - uv.x : right.y - uv.y;
    bool valid = ((x < y ? a : b) < 0) != (center.a - midpoint < 0);
    float edge = min(x, y) * (-(1.0 / (y + x))) + 0.5;
    float average = ((ns + we) * 2.0 + ((nw.w + sw) + (ne + se.y))) * (1.0 / 12.0);
    float blend = clamp(abs(average - center.a) * (1.0 / range), 0.0, 1.0);
    float cubic = (-2.0 * blend + 3.0) * (blend * blend);
    float offset = max(valid ? edge : 0.0, cubic * cubic * 0.75);
    float2 point = uv + axis * (offset * width);
    return float4(diffuseMap.SampleLevel(point, 0).rgb, center.a);
}

[shader("fragment")]
float4 fxaaF(float2 vary_fragcoord : TEXCOORD0, float2 vary_tc : TEXCOORD1, out float depth : SV_Depth) : SV_Target
{
    float4 result = smoothEdge(vary_tc);
    depth = depthMap.Sample(vary_fragcoord);
    return result;
}
