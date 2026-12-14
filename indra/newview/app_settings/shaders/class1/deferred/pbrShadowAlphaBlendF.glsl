/**
 * @file pbrShadowAlphaBlendF.glsl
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

out vec4 frag_color;

uniform sampler2D diffuseMap;

in vec4 post_pos;
in float target_pos_x;
in vec4 vertex_color;
in vec2 vary_texcoord0;
uniform float minimum_alpha;

#if defined(STOCHASTIC_SHADOW_ALPHA)
// <Vulkanstorm/> dither origin: the origin of the projector tile being rendered in the atlas, so the dither does not
// depend on where the tile sits; in a sun cascade pass (Stochastic) -(k mod 2^16), k the map corner's index on the world
// grid, so the dither follows the world texel while the camera walks; 0 for every other pass
uniform vec2 shadow_tile_origin;
uniform float shadow_local_alpha_cutoff;
#endif

void main()
{
#if defined(SHADOW_TRANSMITTANCE)
    // <Vulkanstorm> Tinted translucent shadows (GLTF PBR stained glass & sheer fabrics):
    // baseColorTexture (sRGB -> linear) * baseColorFactor (linear).
    vec4 tex = texture(diffuseMap, vary_texcoord0.xy);
    float alpha = tex.a * vertex_color.a;
    if (alpha <= 0.02 || alpha >= 0.98)
    {
        discard;
    }
    vec3 lin = clamp(tex.rgb * vertex_color.rgb, vec3(0.0), vec3(1.0));
    vec3 absorb = (vec3(1.0) - lin) * 2.4 + vec3(0.35);
    vec3 trans = exp(-alpha * absorb);
    frag_color = vec4(trans, gl_FragCoord.z);
#else
    float alpha = texture(diffuseMap,vary_texcoord0.xy).a;

    alpha *= vertex_color.a;

#if defined(STOCHASTIC_SHADOW_ALPHA)
    // In transmittance-enabled depth passes (minimum_alpha >= 0.98), discard translucent fragments
    // so only opaque pixels write depth while the transmittance pass handles alpha < 0.98.
    if (minimum_alpha >= 0.98 && alpha < minimum_alpha)
    {
        discard;
    }
#endif

    if (alpha < 0.05) // treat as totally transparent
    {
        discard;
    }

#if defined(STOCHASTIC_SHADOW_ALPHA)
    // <Vulkanstorm/> Stochastic shadows: a texel is solid from 0.98 up; below that it lets light through in
    // proportion to its transparency (Legacy keeps the stock 0.88 below).
    if (alpha < 0.98)
#else
    if (alpha < 0.88) // treat as semi-transparent
#endif
    {
#if defined(STOCHASTIC_SHADOW_ALPHA)
        if (shadow_local_alpha_cutoff > 0.0)
        {
            if (alpha < shadow_local_alpha_cutoff)
            {
                discard;
            }
        }
        else
        {
            // <Vulkanstorm/> Stochastic shadows: hashed per-texel dither instead of the column stipple (see shadowAlphaMaskF.glsl)
            float ign = fract(52.9829189 * fract(0.06711056 * (gl_FragCoord.x - shadow_tile_origin.x) + 0.00583715 * (gl_FragCoord.y - shadow_tile_origin.y)));
            if (ign >= alpha)
            {
                discard;
            }
        }
#else
        if (fract(0.5*floor(target_pos_x / post_pos.w )) < 0.25)
        {
            discard;
        }
#endif
    }

    frag_color = vec4(1,1,1,1);
#endif
}
