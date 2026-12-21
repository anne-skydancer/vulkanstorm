// SPDX-License-Identifier: GPL-3.0-or-later
// Upstream notices for the algorithm adapted below.
/**
 * @file SMAA.glsl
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
/**
 * Copyright (C) 2013 Jorge Jimenez (jorge@iryoku.com)
 * Copyright (C) 2013 Jose I. Echevarria (joseignacioechevarria@gmail.com)
 * Copyright (C) 2013 Belen Masia (bmasia@unizar.es)
 * Copyright (C) 2013 Fernando Navarro (fernandn@microsoft.com)
 * Copyright (C) 2013 Diego Gutierrez (diegog@unizar.es)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * this software and associated documentation files (the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to
 * use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
 * of the Software, and to permit persons to whom the Software is furnished to
 * do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software. As clarification, there
 * is no requirement that the copyright notice and permission be included in
 * binary distributions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */
// End upstream notices.
#include "../post/color.slang"

// SMAA 1x, color edges, OpenGL origin. The viewer disables temporal
// reprojection and predication at all four quality settings.
#if QUALITY == 0
static const float threshold = 0.15;
static const int searchLimit = 4;
#elif QUALITY == 1
static const float threshold = 0.10;
static const int searchLimit = 8;
#elif QUALITY == 2
static const float threshold = 0.10;
static const int searchLimit = 16;
static const int diagonalLimit = 8;
#elif QUALITY == 3
static const float threshold = 0.05;
static const int searchLimit = 32;
static const int diagonalLimit = 16;
#else
#error Unknown SMAA preset
#endif

struct Grid
{
    float4 SMAA_RT_METRICS;
};
[[vk::binding(0, 0)]] ConstantBuffer<Grid> grid;
[[vk::binding(1, 0)]] Sampler2D<float4> diffuseRect;
[[vk::binding(2, 0)]] Sampler2D<float4> edgesTex;
[[vk::binding(3, 0)]] Sampler2D<float4> areaTex;
[[vk::binding(4, 0)]] Sampler2D<float4> searchTex;
[[vk::binding(5, 0)]] Sampler2D<float4> blendTex;

void edgeCoordinates(float2 uv, out float4 offsets[3])
{
    float4 scale = grid.SMAA_RT_METRICS.xyxy;
    offsets[0] = fma(scale, float4(-1, 0, 0, 1), uv.xyxy);
    offsets[1] = fma(scale, float4(1, 0, 0, -1), uv.xyxy);
    offsets[2] = fma(scale, float4(-2, 0, 0, 2), uv.xyxy);
}

void lineCoordinates(float2 uv, out float2 location, out float4 offsets[3])
{
    float4 metrics = grid.SMAA_RT_METRICS;
    location = uv * metrics.zw;
    offsets[0] = fma(metrics.xyxy, float4(-0.25, 0.125, 1.25, 0.125), uv.xyxy);
    offsets[1] = fma(metrics.xyxy, float4(-0.125, 0.25, -0.125, -1.25), uv.xyxy);
    offsets[2] = fma(metrics.xxyy, float4(-2, 2, 2, -2) * float(searchLimit),
                     float4(offsets[0].xz, offsets[1].yw));
}

void blendCoordinates(float2 uv, out float4 offset)
{
    offset = fma(grid.SMAA_RT_METRICS.xyxy, float4(1, 0, 0, -1), uv.xyxy);
}

[shader("vertex")]
float4 SMAAEdgeDetectV(float3 position : POSITION, out float2 vary_texcoord0 : TEXCOORD0,
                       out float4 vary_offset[3] : TEXCOORD1) : SV_Position
{
    vary_texcoord0 = position.xy * 0.5 + 0.5;
    edgeCoordinates(vary_texcoord0, vary_offset);
    return float4(position, 1);
}

[shader("vertex")]
float4 SMAABlendWeightsV(float3 position : POSITION, out float2 vary_texcoord0 : TEXCOORD0,
                         out float2 vary_pixcoord : TEXCOORD1, out float4 vary_offset[3] : TEXCOORD2) : SV_Position
{
    vary_texcoord0 = position.xy * 0.5 + 0.5;
    lineCoordinates(vary_texcoord0, vary_pixcoord, vary_offset);
    return float4(position, 1);
}

[shader("vertex")]
float4 SMAANeighborhoodBlendV(float3 position : POSITION, out float2 vary_texcoord0 : TEXCOORD0,
                              out float4 vary_offset : TEXCOORD1) : SV_Position
{
    vary_texcoord0 = position.xy * 0.5 + 0.5;
    blendCoordinates(vary_texcoord0, vary_offset);
    return float4(position, 1);
}

float contrast(float3 center, float2 uv)
{
    float3 change = abs(center - diffuseRect.Sample(uv).rgb);
    return max(max(change.r, change.g), change.b);
}

float2 colorEdges(float2 uv, float4 offsets[3])
{
    float3 center = diffuseRect.Sample(uv).rgb;
    float2 first = float2(contrast(center, offsets[0].xy), contrast(center, offsets[0].zw));
    float2 result = step(float2(threshold), first);
    if (dot(result, float2(1)) == 0) discard;
    float2 opposite = float2(contrast(center, offsets[1].xy), contrast(center, offsets[1].zw));
    float2 second = float2(contrast(center, offsets[2].xy), contrast(center, offsets[2].zw));
    float2 peak = max(max(first, opposite), second);
    return result * step(float2(max(peak.x, peak.y)), 2.0 * first);
}

[shader("fragment")]
float4 SMAAEdgeDetectF(float2 vary_texcoord0 : TEXCOORD0, float4 vary_offset[3] : TEXCOORD1) : SV_Target
{
    return float4(colorEdges(vary_texcoord0, vary_offset), 0, 0);
}

static const float2 areaScale = 1.0 / float2(160, 560);
float2 areaLookup(float2 pixel, float offset)
{
    float2 address = fma(areaScale, pixel, 0.5 * areaScale);
    address.x += offset;
    address.y = 1 - address.y;
    return areaTex.SampleLevel(address, 0).rg;
}

#if QUALITY >= 2
float2 decodeEdge(float2 sample)
{
    sample.r *= abs(5.0 * sample.r - 3.75);
    return round(sample);
}

float2 diagonal(float2 uv, float2 direction, bool shifted, out float2 edge)
{
    float4 location = float4(uv, -1, 1);
    if (shifted) location.x += 0.25 * grid.SMAA_RT_METRICS.x;
    edge = 0;
    while (location.z < float(diagonalLimit - 1) && location.w > 0.9)
    {
        location.xyz = fma(float3(grid.SMAA_RT_METRICS.xy, 1), float3(direction, 1), location.xyz);
        edge = edgesTex.SampleLevel(location.xy, 0).rg;
        if (shifted) edge = decodeEdge(edge);
        location.w = dot(edge, float2(0.5));
    }
    return location.zw;
}

float2 diagonalArea(float4 ends, float4 crossings)
{
    float2 codes = fma(float2(2), crossings.xz, crossings.yw);
    codes = select(ends.zw >= 0.9, float2(0), codes);
    return areaLookup(fma(float2(20), codes, ends.xy), 0.5);
}

float2 diagonalWeights(float2 uv, float2 line)
{
    float2 weights = 0;
    float4 d = 0;
    float2 end;
    if (line.r > 0)
    {
        d.xz = diagonal(uv, float2(-1, -1), false, end);
        d.x += float(end.y > 0.9);
    }
    d.yw = diagonal(uv, float2(1, 1), false, end);
    if (d.x + d.y > 2)
    {
        float4 coords = fma(float4(-d.x + 0.25, -d.x, d.y, d.y + 0.25), grid.SMAA_RT_METRICS.xyxy, uv.xyxy);
        float2 a = edgesTex.SampleLevel(coords.xy, 0, int2(-1, 0)).rg;
        float2 b = edgesTex.SampleLevel(coords.zw, 0, int2(1, 0)).rg;
        weights += diagonalArea(d, float4(decodeEdge(a).yx, decodeEdge(b).yx));
    }

    d.xz = diagonal(uv, float2(-1, 1), true, end);
    if (edgesTex.SampleLevel(uv, 0, int2(1, 0)).r > 0)
    {
        d.yw = diagonal(uv, float2(1, -1), true, end);
        d.y += float(end.y > 0.9);
    }
    else d.yw = 0;
    if (d.x + d.y > 2)
    {
        float4 coords = fma(float4(-d.x, d.x, d.y, -d.y), grid.SMAA_RT_METRICS.xyxy, uv.xyxy);
        float4 crosses;
        crosses.x = edgesTex.SampleLevel(coords.xy, 0, int2(-1, 0)).g;
        crosses.y = edgesTex.SampleLevel(coords.xy, 0, int2(0, 1)).r;
        crosses.zw = edgesTex.SampleLevel(coords.zw, 0, int2(1, 0)).gr;
        weights += diagonalArea(d, crosses).gr;
    }
    return weights;
}

float2 roundCorners(float2 weights, float2 distance, float4 samples)
{
    float2 direction = step(distance.xy, distance.yx);
    float2 scale = 0.75 * direction / (direction.x + direction.y);
    float2 factor = 1;
    factor -= scale.x * samples.xz;
    factor -= scale.y * samples.yw;
    return weights * clamp(factor, 0, 1);
}
#endif

float spanLength(float2 edge, bool positive)
{
    float2 bias = float2(positive ? 33.5 : 0.5, 32.5) / float2(64, 16);
    float2 coord = fma(float2(0.5, -2), edge, bias);
    coord.y = 1 - coord.y;
    return searchTex.SampleLevel(coord, 0).r;
}

float horizontalEnd(float2 uv, float boundary, bool right)
{
    float2 edge = float2(0, 1);
    float2 stepUV = float2(right ? 2 : -2, 0);
    while ((right ? uv.x < boundary : uv.x > boundary) && edge.g > 0.8281 && edge.r == 0)
    {
        edge = edgesTex.SampleLevel(uv, 0).rg;
        uv = fma(stepUV, grid.SMAA_RT_METRICS.xy, uv);
    }
    float offset = fma(-(255.0 / 127.0), spanLength(edge, right), 3.25);
    // Keep the sign on the per-pixel correction. Negating the uniform here
    // changes right endpoints in partial quads on llvmpipe with diagonals on.
    return fma(grid.SMAA_RT_METRICS.x, right ? -offset : offset, uv.x);
}

float verticalEnd(float2 uv, float boundary, bool down)
{
    float2 edge = float2(1, 0);
    float2 stepUV = float2(0, down ? -2 : 2);
    while ((down ? uv.y > boundary : uv.y < boundary) && edge.r > 0.8281 && edge.g == 0)
    {
        edge = edgesTex.SampleLevel(uv, 0).rg;
        uv = fma(stepUV, grid.SMAA_RT_METRICS.xy, uv);
    }
    float offset = fma(-(255.0 / 127.0), spanLength(edge.gr, down), 3.25);
    return fma(down ? -grid.SMAA_RT_METRICS.y : grid.SMAA_RT_METRICS.y, -offset, uv.y);
}

float2 lineArea(float2 distance, float a, float b)
{
    return areaLookup(fma(float2(16), round(4.0 * float2(a, b)), sqrt(distance)), 0);
}

float4 blendWeights(float2 uv, float2 location, float4 offsets[3])
{
    float4 result = 0;
    float2 edge = edgesTex.Sample(uv).rg;
    if (edge.g > 0)
    {
#if QUALITY >= 2
        result.rg = diagonalWeights(uv, edge);
        if (result.r == -result.g)
#endif
        {
            float left = horizontalEnd(offsets[0].xy, offsets[2].x, false);
            float right = horizontalEnd(offsets[0].zw, offsets[2].y, true);
            float2 d = abs(round(fma(grid.SMAA_RT_METRICS.zz, float2(left, right), -location.xx)));
            float a = edgesTex.SampleLevel(float2(left, offsets[1].y), 0).r;
            float b = edgesTex.SampleLevel(float2(right, offsets[1].y), 0, int2(1, 0)).r;
            result.rg = lineArea(d, a, b);
#if QUALITY >= 2
            float2 p = float2(left, uv.y), q = float2(right, uv.y);
            float4 corners = float4(edgesTex.SampleLevel(p, 0, int2(0, -1)).r,
                                    edgesTex.SampleLevel(q, 0, int2(1, -1)).r,
                                    edgesTex.SampleLevel(p, 0, int2(0, 2)).r,
                                    edgesTex.SampleLevel(q, 0, int2(1, 2)).r);
            result.rg = roundCorners(result.rg, d, corners);
#endif
        }
#if QUALITY >= 2
        else edge.r = 0;
#endif
    }
    if (edge.r > 0)
    {
        float top = verticalEnd(offsets[1].xy, offsets[2].z, false);
        float bottom = verticalEnd(offsets[1].zw, offsets[2].w, true);
        float2 d = abs(round(fma(grid.SMAA_RT_METRICS.ww, float2(top, bottom), -location.yy)));
        float a = edgesTex.SampleLevel(float2(offsets[0].x, top), 0).g;
        float b = edgesTex.SampleLevel(float2(offsets[0].x, bottom), 0, int2(0, -1)).g;
        result.ba = lineArea(d, a, b);
#if QUALITY >= 2
        float2 p = float2(uv.x, top), q = float2(uv.x, bottom);
        float4 corners = float4(edgesTex.SampleLevel(p, 0, int2(1, 0)).g,
                                edgesTex.SampleLevel(q, 0, int2(1, -1)).g,
                                edgesTex.SampleLevel(p, 0, int2(-2, 0)).g,
                                edgesTex.SampleLevel(q, 0, int2(-2, -1)).g);
        result.ba = roundCorners(result.ba, d, corners);
#endif
    }
    return result;
}

[shader("fragment")]
float4 SMAABlendWeightsF(float2 vary_texcoord0 : TEXCOORD0, float2 vary_pixcoord : TEXCOORD1,
                         float4 vary_offset[3] : TEXCOORD2) : SV_Target
{
    return blendWeights(vary_texcoord0, vary_pixcoord, vary_offset);
}

float4 blendNeighborhood(float2 uv, float4 offset)
{
    float4 weights;
    weights.x = blendTex.Sample(offset.xy).a;
    weights.y = blendTex.Sample(offset.zw).g;
    weights.wz = blendTex.Sample(uv).xz;
    if (dot(weights, float4(1)) < 1e-5)
    {
        float4 base = diffuseRect.SampleLevel(uv, 0);
        base.rgb = linear_to_srgb(srgb_to_linear(base.rgb));
        return base;
    }
    bool horizontal = max(weights.x, weights.z) > max(weights.y, weights.w);
    float4 delta = horizontal ? float4(weights.x, 0, weights.z, 0) : float4(0, -weights.y, 0, -weights.w);
    float2 mix = horizontal ? weights.xz : weights.yw;
    mix /= dot(mix, float2(1));
    float2 scale = grid.SMAA_RT_METRICS.xy;
    float4 taps = fma(delta, float4(scale, -scale), uv.xyxy);
    float4 a = diffuseRect.SampleLevel(taps.xy, 0);
    float4 b = diffuseRect.SampleLevel(taps.zw, 0);
    a.rgb = srgb_to_linear(a.rgb);
    b.rgb = srgb_to_linear(b.rgb);
    float4 color = mix.x * a + mix.y * b;
    color.rgb = linear_to_srgb(color.rgb);
    return color;
}

[shader("fragment")]
float4 SMAANeighborhoodBlendF(float2 vary_texcoord0 : TEXCOORD0, float4 vary_offset : TEXCOORD1) : SV_Target
{
    return blendNeighborhood(vary_texcoord0, vary_offset);
}
