/**
 * @file shadowAlphaTransF.glsl
 * @brief Tinted translucent shadow transmittance pass (classic alpha-blend faces)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
 */

/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

in vec4 vertex_color;
in vec2 vary_texcoord0;

void main()
{
    vec4 tex = diffuseLookup(vary_texcoord0.xy);
    float alpha = tex.a;
    vec3 albedo = tex.rgb;
#if !defined(IS_FULLBRIGHT)
    alpha *= vertex_color.a;
    albedo *= vertex_color.rgb;
#endif
    // Only translucent fragments (0.02 < alpha < 0.98) contribute to the RGBA16 transmittance map;
    // opaque fragments (>= 0.98) write to the opaque shadow depth buffer in Pass 1.
    if (alpha <= 0.02 || alpha >= 0.98)
    {
        discard;
    }
    vec3 lin = pow(clamp(albedo, vec3(0.0), vec3(1.0)), vec3(2.2));
    vec3 absorb = (vec3(1.0) - lin) * 2.4 + vec3(0.35);
    vec3 trans = exp(-alpha * absorb);
    frag_color = vec4(trans, gl_FragCoord.z);
}
