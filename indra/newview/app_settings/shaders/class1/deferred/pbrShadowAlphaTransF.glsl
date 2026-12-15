/**
 * @file pbrShadowAlphaTransF.glsl
 * @brief Tinted translucent shadow transmittance pass (GLTF PBR alpha-blend faces)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
 */

/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

uniform sampler2D diffuseMap;

in vec4 vertex_color;
in vec2 vary_texcoord0;

void main()
{
    vec4 tex = texture(diffuseMap, vary_texcoord0.xy);
    float alpha = tex.a * vertex_color.a;
    if (alpha <= 0.02)
    {
        discard;
    }
    vec3 lin = clamp(tex.rgb * vertex_color.rgb, vec3(0.0), vec3(1.0));
    vec3 absorb = (vec3(1.0) - lin) * 2.4 + vec3(0.35);
    vec3 trans = exp(-alpha * absorb) * (1.0 - smoothstep(0.80, 0.98, alpha));
    frag_color = vec4(trans, gl_FragCoord.z);
}
