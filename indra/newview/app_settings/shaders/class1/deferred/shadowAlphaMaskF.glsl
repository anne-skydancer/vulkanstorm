/**
 * @file shadowAlphaMaskF.glsl
 *
 * $LicenseInfo:firstyear=2011&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2011, Linden Research, Inc.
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

/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

in vec4 post_pos;
in float target_pos_x;
in vec4 vertex_color;
in vec2 vary_texcoord0;
uniform float minimum_alpha;
#if defined(STOCHASTIC_SHADOW_ALPHA)
uniform float shadow_solid_alpha; // <Vulkanstorm/> 0.98 for blend faces; 0.0 for mask faces, which never dither
#endif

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
    // <Vulkanstorm> Tinted translucent shadows (stained glass & sheer fabrics):
    // Beer-Lambert color filtering written into RGBA16 transmittance map with multiplicative RGB + MIN depth.
    vec4 tex = diffuseLookup(vary_texcoord0.xy);
    float alpha = tex.a;
    vec3 albedo = tex.rgb;
#if !defined(IS_FULLBRIGHT)
    alpha *= vertex_color.a;
    albedo *= vertex_color.rgb;
#endif
    if (alpha <= 0.02 || alpha >= 0.98)
    {
        discard;
    }
    vec3 lin = pow(clamp(albedo, vec3(0.0), vec3(1.0)), vec3(2.2));
    vec3 absorb = (vec3(1.0) - lin) * 2.4 + vec3(0.35);
    vec3 trans = exp(-alpha * absorb);
    frag_color = vec4(trans, gl_FragCoord.z);
#else
    float alpha = diffuseLookup(vary_texcoord0.xy).a;

    if (alpha < minimum_alpha)
    {
        discard;
    }

#if !defined(IS_FULLBRIGHT)
    alpha *= vertex_color.a;
#endif

#if defined(STOCHASTIC_SHADOW_ALPHA)
    // In transmittance-enabled depth passes (minimum_alpha >= 0.98), enforce the cutoff on the
    // combined texture * vertex alpha so opaque textures with face opacity < 0.98 do not write dithered depth.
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
    // <Vulkanstorm/> Stochastic shadows: a blend texel is solid from 0.98 up; below that it lets light through in
    // proportion to its transparency (Legacy keeps the stock 0.88 below). A mask face follows the creator's cutoff
    // (minimum_alpha, above) and nothing else: the pass sets shadow_solid_alpha to 0, so it never dithers.
    if (alpha < shadow_solid_alpha)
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
            // <Vulkanstorm/> Stochastic shadows read one texel per ray; a stipple that drops every other texel column
            // reads as columns of light and shade. A hashed per-texel dither (anchored to the world texel through
            // shadow_tile_origin: the projector tile's origin, or the sun cascade's wrapped world-grid index; so it is stable
            // wherever the map is) keeps the fraction alpha of the texels, with no column period. It is still grain at
            // texel scale: static, with no per-layer or per-frame decorrelation, so only the ray jitter averages it. Only
            // blend faces reach it (shadow_solid_alpha is 0 for mask faces).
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
