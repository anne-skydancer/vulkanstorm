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

float saturate_0(float x_0)
{
    return clamp(x_0, 0.0, 1.0);
}

vec2 saturate_1(vec2 x_1)
{
    return clamp(x_1, vec2(0.0), vec2(1.0));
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
        results_0._data[uint(gl_GlobalInvocationID.x)] = uvec4(6U, floatBitsToUint(1.0), 0U, 0U);
        return;
    }
    uint face_2 = faceOf_0(v_2);
    vec3 h_0 = project_0(face_2, v_2);
    vec2 center_0 = h_0.xy / h_0.z * 64.0 - 0.5;
    vec2 base_0 = floor(center_0);
    vec2 _S7 = center_0 - base_0;
    int j_0 = -1;
    uint invalid_0 = 0U;
    uint loads_0 = 0U;
    float visible_0 = 0.0;
    for(;;)
    {
        if(j_0 <= 2)
        {
        }
        else
        {
            break;
        }
        int i_0 = -1;
        uint invalid_1 = invalid_0;
        uint loads_1 = loads_0;
        float visible_1 = visible_0;
        for(;;)
        {
            if(i_0 <= 2)
            {
            }
            else
            {
                break;
            }
            vec2 offset_0 = vec2(float(i_0), float(j_0));
            vec2 w_0 = saturate_1(2.0 - abs(offset_0 - _S7));
            float weight_0 = w_0.x * w_0.y;
            if(weight_0 == 0.0)
            {
                i_0 = i_0 + 1;
                continue;
            }
            vec3 ray_0 = unproject_0(face_2, (base_0 + offset_0 + 0.5) / 64.0);
            uint other_0 = faceOf_0(ray_0);
            vec3 s_0 = project_0(other_0, ray_0);
            float _S8 = s_0.z;
            uvec2 texel_0 = min(uvec2(saturate_1(0.5 * (s_0.xy / _S8 + 1.0)) * 128.0), uvec2(127U));
            uvec4 entry_0 = pages_0._data[uint(4U * other_0 + texel_0.x / 64U + 2U * (texel_0.y / 64U))];
            if(!valid_0(entry_0, q_0.expected_0.xyz))
            {
                invalid_1 = invalid_1 + 1U;
                i_0 = i_0 + 1;
                continue;
            }
            ivec4 _S9 = ivec4(ivec2(texel_0 % 64U), int(entry_0.x), 0);
            uint _S10 = loads_1 + 1U;
            float _S11 = max(0.05000000074505806, r_0 * _S8 / length(ray_0) - 0.00100000004749745);
            float visible_2;
            if((depthNumerator_0(_S11) / _S11) >= (texelFetch((depths_0), ((_S9)).xyz, ((_S9)).w).x))
            {
                visible_2 = visible_1 + weight_0;
            }
            else
            {
                visible_2 = visible_1;
            }
            loads_1 = _S10;
            visible_1 = visible_2;
            i_0 = i_0 + 1;
        }
        j_0 = j_0 + 1;
        invalid_0 = invalid_1;
        loads_0 = loads_1;
        visible_0 = visible_1;
    }
    results_0._data[uint(gl_GlobalInvocationID.x)] = uvec4(face_2, floatBitsToUint(saturate_0(visible_0 / 9.0)), loads_0, invalid_0);
    return;
}
