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
    // Discard fully transparent fragments; keep opaque cores (>= 0.98) writing (0, 0, 0, z)
    // and smoothly fade transmittance to 0 over [0.80, 0.98] so alpha-blended leaf edges
    // never leave a bright seam or halo at the opaque/translucent boundary.
    if (alpha <= 0.02)
    {
        discard;
    }
    vec3 lin = pow(clamp(albedo, vec3(0.0), vec3(1.0)), vec3(2.2));
    vec3 absorb = (vec3(1.0) - lin) * 2.4 + vec3(0.35);
    vec3 trans = exp(-alpha * absorb) * (1.0 - smoothstep(0.80, 0.98, alpha));
    frag_color = vec4(trans, gl_FragCoord.z);
}
