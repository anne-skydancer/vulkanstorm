// SPDX-License-Identifier: GPL-3.0-or-later
// The avatar shadow pass programs (cast, depth, screen, resolve), compiled into the viewer.
// The text was generated from Slang sources that are kept under the tag
// archive/llrender-redesign/2026-12-23; it is maintained here as GLSL until the "Slang only" work takes it over.
#pragma once
namespace llproxy::source {
inline constexpr char version[]="2422c1f25bd3b806fd50";
inline constexpr char cast[]=R"PROXY(#version 460
layout(row_major) uniform;
layout(row_major) buffer;
struct Settings_0
{
    vec4 originNear_0;
    vec4 rightScale_0;
    vec4 upScale_0;
    vec4 frontFar_0;
};

layout(binding = 0)
layout(std140) uniform block_Settings_0
{
    vec4 originNear_0;
    vec4 rightScale_0;
    vec4 upScale_0;
    vec4 frontFar_0;
}settings_0;
layout(location = 0)
in vec3 p_0;

void main()
{
    vec3 v_0 = p_0 - settings_0.originNear_0.xyz;
    float d_0 = dot(v_0, settings_0.frontFar_0.xyz);
    float n_0 = settings_0.originNear_0.w;
    float f_0 = settings_0.frontFar_0.w;
    gl_Position = vec4(vec2(dot(v_0, settings_0.rightScale_0.xyz) * settings_0.rightScale_0.w, dot(v_0, settings_0.upScale_0.xyz) * settings_0.upScale_0.w), 2.0 * (d_0 - n_0) * f_0 / (f_0 - n_0) - d_0, d_0);
    return;
}

)PROXY";
inline constexpr char depth[]=R"PROXY(#version 460
layout(row_major) uniform;
layout(row_major) buffer;
void main()
{
    return;
}

)PROXY";
inline constexpr char screen[]=R"PROXY(#version 460
layout(row_major) uniform;
layout(row_major) buffer;
void main()
{
    int _S1;
    if(uint(gl_VertexID) == 1U)
    {
        _S1 = 3;
    }
    else
    {
        _S1 = -1;
    }
    float _S2 = float(_S1);
    if(uint(gl_VertexID) == 2U)
    {
        _S1 = 3;
    }
    else
    {
        _S1 = -1;
    }
    gl_Position = vec4(_S2, float(_S1), 0.0, 1.0);
    return;
}

)PROXY";
inline constexpr char resolve[]=R"PROXY(#version 460
layout(row_major) uniform;
layout(row_major) buffer;
struct Settings_0
{
    vec4 originNear_0;
    vec4 rightScale_0;
    vec4 upScale_0;
    vec4 frontFar_0;
};

layout(binding = 0)
layout(std140) uniform block_Settings_0
{
    vec4 originNear_0;
    vec4 rightScale_0;
    vec4 upScale_0;
    vec4 frontFar_0;
}settings_0;
layout(binding = 12)
uniform sampler2DMSArray hits_0;

vec2 saturate_0(vec2 x_0)
{
    return clamp(x_0, vec2(0.0), vec2(1.0));
}

layout(location = 0)
out uint entryPointParam_proxyResolve_0;

void main()
{
    float _S1 = settings_0.originNear_0.w;
    float _S2 = settings_0.frontFar_0.w;
    float  depths_0[8];
    float lo_0 = 1.0;
    float hi_0 = 0.0;
    int i_0 = 0;
    for(;;)
    {
        if(i_0 < 8)
        {
        }
        else
        {
            break;
        }
        float z_0 = (texelFetch((hits_0), (ivec3(ivec2(gl_FragCoord.xy), 0)), ((i_0))).x);
        float d_0;
        if(z_0 < 1.0)
        {
            d_0 = _S1 / (_S2 - z_0 * (_S2 - _S1));
        }
        else
        {
            d_0 = 1.0;
        }
        depths_0[i_0] = d_0;
        float _S3 = min(lo_0, d_0);
        float _S4;
        if(d_0 < 1.0)
        {
            _S4 = d_0;
        }
        else
        {
            _S4 = 0.0;
        }
        float _S5 = max(hi_0, _S4);
        int _S6 = i_0 + 1;
        lo_0 = _S3;
        hi_0 = _S5;
        i_0 = _S6;
    }
    if(lo_0 >= 1.0)
    {
        entryPointParam_proxyResolve_0 = 0U;
        return;
    }
    float _S7 = 0.5 * (lo_0 + hi_0);
    ivec2 _S8 = ivec2(0);
    vec2 _S9 = vec2(_S8);
    uvec2 _S10 = uvec2(_S8);
    int j_0 = 0;
    vec2 sums_0 = _S9;
    uvec2 votes_0 = _S10;
    for(;;)
    {
        if(j_0 < 8)
        {
        }
        else
        {
            break;
        }
        float d_1 = depths_0[j_0];
        if((depths_0[j_0]) >= 1.0)
        {
            j_0 = j_0 + 1;
            continue;
        }
        bool first_0 = d_1 <= _S7;
        vec2 _S11;
        if(first_0)
        {
            _S11 = vec2(d_1, 0.0);
        }
        else
        {
            _S11 = vec2(0.0, d_1);
        }
        vec2 sums_1 = sums_0 + _S11;
        uvec2 _S12;
        if(first_0)
        {
            _S12 = uvec2(1U, 0U);
        }
        else
        {
            _S12 = uvec2(0U, 1U);
        }
        uvec2 votes_1 = votes_0 + _S12;
        sums_0 = sums_1;
        votes_0 = votes_1;
        j_0 = j_0 + 1;
    }
    uvec2 _S13 = uvec2(round(saturate_0(sums_0 / vec2(max(votes_0, uvec2(ivec2(1))))) * 4095.0));
    entryPointParam_proxyResolve_0 = (((_S13.x) | ((_S13.y) << 12)) | ((votes_0.x) << 24)) | ((votes_0.y) << 28);
    return;
}

)PROXY";
}
