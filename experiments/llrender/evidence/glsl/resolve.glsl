// SPDX-License-Identifier: GPL-3.0-or-later
#version 460
layout(row_major) uniform;
layout(row_major) buffer;
struct Query_0
{
    vec4 position_0;
    uvec4 expected_0;
};

layout(std430, binding = 4) readonly buffer StructuredBuffer_Query_t_0 {
    Query_0 _data[];
} queries_0;
layout(std430, binding = 5) buffer StructuredBuffer_vectorx3Cuintx2C4x3E_t_0 {
    uvec4 _data[];
} results_0;
layout(std430, binding = 2) readonly buffer StructuredBuffer_vectorx3Cuintx2C4x3E_t_1 {
    uvec4 _data[];
} pages_0;
layout(binding = 3)
uniform sampler2DArray depths_0;

vec2 saturate_0(vec2 x_0)
{
    return clamp(x_0, vec2(0.0), vec2(1.0));
}

uint faceOf_0(vec3 v_0)
{
    vec3 a_0 = abs(v_0);
    float _S1 = a_0.y;
    float _S2 = a_0.z;
    int _S3;
    if((a_0.x) >= (max(_S1, _S2)))
    {
        if((v_0.x) >= 0.0)
        {
            _S3 = 0;
        }
        else
        {
            _S3 = 1;
        }
        return uint(_S3);
    }
    if(_S1 >= _S2)
    {
        if((v_0.y) >= 0.0)
        {
            _S3 = 2;
        }
        else
        {
            _S3 = 3;
        }
        return uint(_S3);
    }
    if((v_0.z) >= 0.0)
    {
        _S3 = 4;
    }
    else
    {
        _S3 = 5;
    }
    return uint(_S3);
}

vec3 project_0(uint face_0, vec3 v_1)
{
    switch(face_0)
    {
    case 0U:
        {
            return vec3(- v_1.z, - v_1.y, v_1.x);
        }
    case 1U:
        {
            return vec3(v_1.z, - v_1.y, - v_1.x);
        }
    case 2U:
        {
            return vec3(v_1.x, v_1.z, v_1.y);
        }
    case 3U:
        {
            return vec3(v_1.x, - v_1.z, - v_1.y);
        }
    case 4U:
        {
            return vec3(v_1.x, - v_1.y, v_1.z);
        }
    default:
        {
            return vec3(- v_1.x, - v_1.y, - v_1.z);
        }
    }
}

vec3 unproject_0(uint face_1, vec2 p_0)
{
    switch(face_1)
    {
    case 0U:
        {
            return vec3(1.0, - p_0.y, - p_0.x);
        }
    case 1U:
        {
            return vec3(-1.0, - p_0.y, p_0.x);
        }
    case 2U:
        {
            return vec3(p_0.x, 1.0, p_0.y);
        }
    case 3U:
        {
            return vec3(p_0.x, -1.0, - p_0.y);
        }
    case 4U:
        {
            return vec3(p_0.x, - p_0.y, 1.0);
        }
    default:
        {
            return vec3(- p_0.x, - p_0.y, -1.0);
        }
    }
}

bool valid_0(uvec4 page_0, uvec3 expected_1)
{
    bool _S4;
    if((page_0.x) < 30U)
    {
        _S4 = (all(bvec3((equal(page_0.yzw,expected_1)))));
    }
    else
    {
        _S4 = false;
    }
    return _S4;
}

float depthNumerator_0(float d_0)
{
    return 0.05000000074505806 * (16.0 - d_0) / 15.94999980926513672;
}

layout(local_size_x = 32, local_size_y = 1, local_size_z = 1) in;
void main()
{
    uvec2 _S5 = uvec2(queries_0._data.length(), 32);
    if((gl_GlobalInvocationID.x) >= (_S5.x))
    {
        return;
    }
    Query_0 q_0 = queries_0._data[uint(gl_GlobalInvocationID.x)];
    vec3 v_2 = q_0.position_0.xyz;
    float r_0 = length(v_2);
    bool _S6;
    if(r_0 <= 0.05000000074505806)
    {
        _S6 = true;
    }
    else
    {
        _S6 = r_0 >= 16.0;
    }
    if(_S6)
    {
        results_0._data[uint(gl_GlobalInvocationID.x)] = uvec4(6U, 0U, 0U, 0U);
        return;
    }
    uint face_2 = faceOf_0(v_2);
    vec3 _S7 = project_0(face_2, v_2);
    int j_0 = -1;
    uint missing_0 = 0U;
    uint parents_0 = 0U;
    uint blocked_0 = 0U;
    for(;;)
    {
        if(j_0 <= 1)
        {
        }
        else
        {
            break;
        }
        int i_0 = -1;
        uint missing_1 = missing_0;
        uint parents_1 = parents_0;
        uint blocked_1 = blocked_0;
        for(;;)
        {
            if(i_0 <= 1)
            {
            }
            else
            {
                break;
            }
            vec3 ray_0 = unproject_0(face_2, _S7.xy / _S7.z + vec2(float(i_0), float(j_0)) / 64.0);
            uint other_0 = faceOf_0(ray_0);
            vec3 s_0 = project_0(other_0, ray_0);
            float _S8 = s_0.z;
            uvec2 texel_0 = min(uvec2(saturate_0(0.5 * (s_0.xy / _S8 + 1.0)) * 128.0), uvec2(127U));
            uvec4 entry_0 = pages_0._data[uint(4U * other_0 + texel_0.x / 64U + 2U * (texel_0.y / 64U))];
            uvec3 _S9 = q_0.expected_0.xyz;
            uint parents_2;
            uvec4 entry_1;
            uvec2 texel_1;
            if(!valid_0(entry_0, _S9))
            {
                uvec4 entry_2 = pages_0._data[uint(24U + other_0)];
                if(!valid_0(entry_2, _S9))
                {
                    missing_1 = missing_1 + 1U;
                    i_0 = i_0 + 1;
                    continue;
                }
                uint _S10 = parents_1 + 1U;
                uvec2 texel_2 = texel_0 >> 1;
                entry_1 = entry_2;
                texel_1 = texel_2;
                parents_2 = _S10;
            }
            else
            {
                entry_1 = entry_0;
                texel_1 = texel_0;
                parents_2 = parents_1;
            }
            ivec4 _S11 = ivec4(ivec2(texel_1 % 64U), int(entry_1.x), 0);
            float _S12 = max(0.05000000074505806, r_0 * _S8 / length(ray_0) - 0.00100000004749745);
            uint blocked_2;
            if((depthNumerator_0(_S12) / _S12) < (texelFetch((depths_0), ((_S11)).xyz, ((_S11)).w).x))
            {
                blocked_2 = blocked_1 + 1U;
            }
            else
            {
                blocked_2 = blocked_1;
            }
            parents_1 = parents_2;
            blocked_1 = blocked_2;
            i_0 = i_0 + 1;
        }
        j_0 = j_0 + 1;
        missing_0 = missing_1;
        parents_0 = parents_1;
        blocked_0 = blocked_1;
    }
    results_0._data[uint(gl_GlobalInvocationID.x)] = uvec4(face_2, blocked_0, parents_0, missing_0);
    return;
}
