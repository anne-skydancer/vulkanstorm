/**
 * @file impostorF.glsl
 *
 * $LicenseInfo:firstyear=2011&license=viewerlgpl$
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

/*[EXTRA_CODE_HERE]*/

out vec4 frag_data[4];

uniform float minimum_alpha;


uniform sampler2D diffuseMap;
uniform sampler2D normalMap;
uniform sampler2D specularMap;
uniform int material_attachments;
#if defined(HAS_EMISSIVE)
uniform sampler2D emissiveMap;
#endif

in vec2 vary_texcoord0;

void main()
{
    vec4 col = texture(diffuseMap, vary_texcoord0.xy);

    if (col.a < minimum_alpha)
    {
        discard;
    }

    vec4 norm = texture(normalMap,   vary_texcoord0.xy);
    vec4 spec = texture(specularMap, vary_texcoord0.xy);

    frag_data[0] = vec4(col.rgb, 0.0);
    frag_data[1] = spec;
    // The alpha mask owns diffuse.a. Material type lives in normal.a.
    // Read that discrete flag without interpolating across a material seam.
    // Alpha-only pixels and solid silhouettes retain the legacy path.
    ivec2 size = textureSize(normalMap, 0);
    ivec2 pixel = clamp(ivec2(vary_texcoord0 * vec2(size)), ivec2(0), size - 1);
    bool pbr = material_attachments >= 3 &&
               GET_GBUFFER_FLAG(texelFetch(normalMap, pixel, 0).a, GBUFFER_FLAG_HAS_PBR);
    frag_data[2] = vec4(norm.xyz, pbr ? GBUFFER_FLAG_HAS_PBR : GBUFFER_FLAG_HAS_ATMOS);

#if defined(HAS_EMISSIVE)
    frag_data[3] = pbr && material_attachments >= 4
        ? vec4(texelFetch(emissiveMap, pixel, 0).rgb, 0.0) : vec4(0.0);
#endif
}
