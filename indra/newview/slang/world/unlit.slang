// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file emissiveF.glsl
 *
 * $LicenseInfo:firstyear=2005&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2005, Linden Research, Inc.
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
 * @file pbrglowF.glsl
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
/**
 * @file pbropaqueF.glsl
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
/**
 * @file deferred/fullbrightF.glsl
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
/**
 * @file fullbrightShinyF.glsl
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
/**
 * @file pbralphaF.glsl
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
/**
* @file materialF.glsl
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

// Inputs are the viewer's per-face colour, UVs and four indexed sampler slots.
// The HUD path deliberately blends in display space. Keep glow's raw alpha
// independent of its clamped green channel.
#define CHANNELS 4
#include "diffuseLookup.slang"

[[vk::binding(4, 0)]] Sampler2D<float4> diffuseMap;
[[vk::binding(5, 0)]] Sampler2D<float4> emissiveMap;
[[vk::binding(6, 0)]]
cbuffer Unlit
{
    float minimum_alpha;
    float3 emissiveColor;
};

float3 linearize(float3 c) { __intrinsic_asm "srgb_to_linear"; }
float3 encode(float3 c) { __intrinsic_asm "linear_to_srgb"; }
void mirror(float3 p) { __intrinsic_asm "mirrorClip"; }
void water(float3 p) { __intrinsic_asm "waterClip"; }
int coverage(float a) { __intrinsic_asm "alpha_stochastic_mask"; }
void atmosphere(float3 p, float3 direction, float factor, out float3 sun,
                out float3 ambient, out float3 additive, out float3 attenuation)
{
    __intrinsic_asm "calcAtmosphericVars";
}
float4 fog(float3 p, float3 additive, float3 attenuation, float4 rgba)
{
    __intrinsic_asm "applySkyAndWaterFog";
}
void probes(inout float3 ambient, inout float3 gloss, inout float3 legacy, float2 uv,
            float3 p, float3 n, float shine, float intensity, bool transparent, float3 light)
{
    __intrinsic_asm "sampleReflectionProbesLegacy";
}
void reflectLegacy(inout float3 color, float3 legacy, float4 spec, float3 p, float3 n, float intensity)
{
    __intrinsic_asm "applyLegacyEnv";
}

[shader("fragment")]
float4 emissive(float4 vertex_color : COLOR, float2 vary_texcoord0 : TEXCOORD0,
                nointerpolation int vary_texture_index : TEXCOORD1) : SV_Target0
{
    float a = diffuseLookup(vary_texcoord0, vary_texture_index).a * vertex_color.a;
    return max(float4(0, a, 0, a), 0.0);
}

float3 emission(float2 uv)
{
    __requirePrelude("vec3 srgb_to_linear(vec3);");
    return emissiveColor * linearize(emissiveMap.Sample(uv).rgb);
}

[shader("fragment")]
float4 glow(float4 vertex_emissive : COLOR, float2 base_color_texcoord : TEXCOORD0,
            float2 emissive_texcoord : TEXCOORD1) : SV_Target0
{
    if (diffuseMap.Sample(base_color_texcoord).a < minimum_alpha) discard;
    float3 rgb = emission(emissive_texcoord);
    float intensity = max(max(rgb.r, rgb.g), rgb.b) * vertex_emissive.a;
    return float4(0.0, max(intensity, 0.0), 0.0, intensity);
}

[shader("fragment")]
float4 hud(float4 vertex_color : COLOR, float2 base_color_texcoord : TEXCOORD0,
           float2 emissive_texcoord : TEXCOORD1) : SV_Target0
{
    __requirePrelude("vec3 linear_to_srgb(vec3);");
    float4 base = diffuseMap.Sample(base_color_texcoord);
    if (base.a * vertex_color.a < minimum_alpha) discard;
    float3 rgb = vertex_color.rgb * linearize(base.rgb);
    return float4(encode(rgb + emission(emissive_texcoord)), 0.0);
}

[shader("fragment")]
float4 fullbright(float4 vertex_color : COLOR, float2 vary_texcoord0 : TEXCOORD0,
                  float3 vary_position : TEXCOORD1, nointerpolation int vary_texture_index : TEXCOORD2
#if STOCHASTIC
                  , out uint mask : SV_Coverage
#endif
                  ) : SV_Target0
{
    __requirePrelude("void mirrorClip(vec3);");
    mirror(vary_position);
#if ALPHA
    __requirePrelude("void waterClip(vec3);");
    water(vary_position);
#endif
    float4 color = diffuseLookup(vary_texcoord0, vary_texture_index);
    float a = color.a * vertex_color.a;
#if MASKED
    // The alpha test is against the original texture, before vertex tint.
    if (color.a < minimum_alpha) discard;
#endif
#if STOCHASTIC
    __requirePrelude("int alpha_stochastic_mask(float);");
    mask = uint(coverage(a));
    return float4(0, 0, 0, max(a, 0.0));
#else
    color = float4(color.rgb * vertex_color.rgb, a);
#if !HUD
    __requirePrelude("vec3 srgb_to_linear(vec3);");
    color.rgb = linearize(color.rgb);
#if ALPHA
    __requirePrelude("void calcAtmosphericVars(vec3,vec3,float,out vec3,out vec3,out vec3,out vec3);");
    __requirePrelude("vec4 applySkyAndWaterFog(vec3,vec3,vec3,vec4);");
    float3 sun, ambient, additive, attenuation;
    atmosphere(vary_position, 0.0, 1.0, sun, ambient, additive, attenuation);
    color.rgb = fog(vary_position, additive, attenuation, color).rgb;
#endif
#endif
    return max(color, 0.0);
#endif
}

[shader("fragment")]
float4 shiny(float4 vertex_color : COLOR, float2 vary_texcoord0 : TEXCOORD0,
             float3 vary_position : TEXCOORD1, float3 vary_texcoord1 : TEXCOORD2,
             nointerpolation int vary_texture_index : TEXCOORD3) : SV_Target0
{
    __requirePrelude("void mirrorClip(vec3);");
    mirror(vary_position);
    float3 rgb = diffuseLookup(vary_texcoord0, vary_texture_index).rgb * vertex_color.rgb;
#if !HUD
    __requirePrelude("vec3 srgb_to_linear(vec3);");
    __requirePrelude("void calcAtmosphericVars(vec3,vec3,float,out vec3,out vec3,out vec3,out vec3);");
    __requirePrelude("void sampleReflectionProbesLegacy(inout vec3,inout vec3,inout vec3,vec2,vec3,vec3,float,float,bool,vec3);");
    __requirePrelude("void applyLegacyEnv(inout vec3,vec3,vec4,vec3,vec3,float);");
    float3 sun, ambient, additive, attenuation;
    atmosphere(vary_position, 0.0, 1.0, sun, ambient, additive, attenuation);
    float3 n = normalize(vary_texcoord1);
    float3 environment = 0.0, gloss = 0.0, legacy = 0.0;
    probes(environment, gloss, legacy, 0.0, vary_position, n, 0.0, vertex_color.a, false, ambient);
    rgb = linearize(rgb);
    reflectLegacy(rgb, legacy, 0.0, vary_position, n, vertex_color.a);
#endif
    return max(float4(rgb, 1.0), 0.0);
}

// The original class-one material programs are diagnostic colours used only
// when a higher shader class could not be loaded.
[shader("fragment")]
float4 missingPbr() : SV_Target0 { return float4(1, 0, 0.5, 0.5); }

[shader("fragment")]
float4 missingBlend() : SV_Target0 { return float4(0.5, 0, 1, 0.5); }

[shader("fragment")]
void missingOpaque(out float4 diffuse : SV_Target0, out float4 specular : SV_Target1,
                   out float4 normal : SV_Target2
#if EMISSIVE
                   , out float4 emissionTarget : SV_Target3
#endif
                   )
{
    diffuse = float4(0.5, 0, 1, 0);
    specular = normal = 0.0;
#if EMISSIVE
    emissionTarget = 0.0;
#endif
}
