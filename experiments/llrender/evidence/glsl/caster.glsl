// SPDX-License-Identifier: GPL-3.0-or-later
#version 460
layout(row_major) uniform;
layout(row_major) buffer;
vec3 project_0(uint face_0, vec3 v_0)
{
    switch(face_0)
    {
    case 0U:
        {
            return vec3(- v_0.z, - v_0.y, v_0.x);
        }
    case 1U:
        {
            return vec3(v_0.z, - v_0.y, - v_0.x);
        }
    case 2U:
        {
            return vec3(v_0.x, v_0.z, v_0.y);
        }
    case 3U:
        {
            return vec3(v_0.x, - v_0.z, - v_0.y);
        }
    case 4U:
        {
            return vec3(v_0.x, - v_0.y, v_0.z);
        }
    default:
        {
            return vec3(- v_0.x, - v_0.y, - v_0.z);
        }
    }
}

float depthNumerator_0(float d_0)
{
    return 0.05000000074505806 * (16.0 - d_0) / 15.94999980926513672;
}

vec4 clipPoint_0(vec3 p_0, uint page_0)
{
    bool _S1 = page_0 < 24U;
    uint face_1;
    if(_S1)
    {
        face_1 = page_0 / 4U;
    }
    else
    {
        face_1 = page_0 - 24U;
    }
    vec3 h_0 = project_0(face_1, p_0);
    vec2 tile_0 = vec2(float(page_0 & 1U), float((page_0 >> 1) & 1U));
    vec2 xy_0;
    if(_S1)
    {
        xy_0 = 2.0 * h_0.xy + (1.0 - 2.0 * tile_0) * h_0.z;
    }
    else
    {
        xy_0 = h_0.xy;
    }
    float _S2 = h_0.z;
    return vec4(xy_0, depthNumerator_0(_S2), _S2);
}

layout(location = 0)
out vec2 entryPointParam_caster_uv_0;

layout(location = 0)
in vec4 v_1;

layout(location = 1)
in uint page_1;

struct Varyings_0
{
    vec4 position_0;
    vec2 uv_0;
};

void main()
{
    Varyings_0 o_0;
    o_0.position_0 = clipPoint_0(v_1.xyz, page_1);
    uint _S3;
    if(page_1 < 24U)
    {
        _S3 = page_1 / 4U;
    }
    else
    {
        _S3 = page_1 - 24U;
    }
    vec3 h_1 = project_0(_S3, v_1.xyz);
    o_0.uv_0 = h_1.xy / max(h_1.z, 0.05000000074505806);
    Varyings_0 _S4 = o_0;
    gl_Position = o_0.position_0;
    entryPointParam_caster_uv_0 = _S4.uv_0;
    return;
}
