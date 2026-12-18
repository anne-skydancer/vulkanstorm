// SPDX-License-Identifier: GPL-3.0-or-later
#version 460
layout(row_major) uniform;
layout(row_major) buffer;
layout(std430, binding = 0) readonly buffer StructuredBuffer_vectorx3Cfloatx2C4x3E_t_0 {
    vec4 _data[];
} vertices_0;
struct Command_0
{
    uint count_0;
    uint instances_0;
    uint firstIndex_0;
    int baseVertex_0;
    uint firstInstance_0;
};

layout(std430, binding = 1) buffer StructuredBuffer_Command_t_0 {
    Command_0 _data[];
} commands_0;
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

Command_0 Command_x24init_0(uint count_1, uint instances_1, uint firstIndex_1, int baseVertex_1, uint firstInstance_1)
{
    Command_0 _S3;
    _S3.count_0 = count_1;
    _S3.instances_0 = instances_1;
    _S3.firstIndex_0 = firstIndex_1;
    _S3.baseVertex_0 = baseVertex_1;
    _S3.firstInstance_0 = firstInstance_1;
    return _S3;
}

layout(local_size_x = 32, local_size_y = 1, local_size_z = 1) in;
void main()
{
    if((gl_GlobalInvocationID.x) >= 360U)
    {
        return;
    }
    uint page_1 = gl_GlobalInvocationID.x / 12U;
    uint q_0 = gl_GlobalInvocationID.x % 12U;
    uint i_0 = 0U;
    uint outside_0 = 63U;
    for(;;)
    {
        if(i_0 < 4U)
        {
        }
        else
        {
            break;
        }
        vec4 p_1 = clipPoint_0(vertices_0._data[uint(4U * q_0 + i_0)].xyz, page_1);
        float _S4 = p_1.x;
        float _S5 = p_1.w;
        float _S6 = - _S5;
        uint _S7;
        if(_S4 < _S6)
        {
            _S7 = 1U;
        }
        else
        {
            _S7 = 0U;
        }
        uint _S8;
        if(_S4 > _S5)
        {
            _S8 = 2U;
        }
        else
        {
            _S8 = 0U;
        }
        uint _S9 = _S7 | _S8;
        float _S10 = p_1.y;
        uint _S11;
        if(_S10 < _S6)
        {
            _S11 = 4U;
        }
        else
        {
            _S11 = 0U;
        }
        uint _S12 = _S9 | _S11;
        uint _S13;
        if(_S10 > _S5)
        {
            _S13 = 8U;
        }
        else
        {
            _S13 = 0U;
        }
        uint _S14 = _S12 | _S13;
        float _S15 = p_1.z;
        uint _S16;
        if(_S15 < 0.0)
        {
            _S16 = 16U;
        }
        else
        {
            _S16 = 0U;
        }
        uint _S17 = _S14 | _S16;
        uint _S18;
        if(_S15 > _S5)
        {
            _S18 = 32U;
        }
        else
        {
            _S18 = 0U;
        }
        uint outside_1 = outside_0 & (_S17 | _S18);
        i_0 = i_0 + 1U;
        outside_0 = outside_1;
    }
    if(outside_0 == 0U)
    {
        i_0 = 1U;
    }
    else
    {
        i_0 = 0U;
    }
    commands_0._data[uint(gl_GlobalInvocationID.x)] = Command_x24init_0(6U, i_0, 0U, int(4U * q_0), page_1);
    return;
}
