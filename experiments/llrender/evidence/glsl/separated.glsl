// SPDX-License-Identifier: GPL-3.0-or-later
#version 460
layout(row_major) uniform;
layout(row_major) buffer;
layout(std430, binding = 0) readonly buffer StructuredBuffer_vectorx3Cfloatx2C4x3E_t_0 {
    vec4 _data[];
} rows_0;
vec4 applyRows_0(uint first_0, vec4 p_0)
{
    return vec4(dot(rows_0._data[uint(first_0)], p_0), dot(rows_0._data[uint(first_0 + 1U)], p_0), dot(rows_0._data[uint(first_0 + 2U)], p_0), dot(rows_0._data[uint(first_0 + 3U)], p_0));
}

layout(location = 0)
in vec4 vertex_0;

void main()
{
    gl_Position = applyRows_0(4U, applyRows_0(0U, vertex_0));
    return;
}
