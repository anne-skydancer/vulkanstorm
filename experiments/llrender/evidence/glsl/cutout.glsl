// SPDX-License-Identifier: GPL-3.0-or-later
#version 460
layout(row_major) uniform;
layout(row_major) buffer;
layout(location = 0)
in vec2 i_uv_0;

void main()
{
    bool _S1;
    if((i_uv_0.x) > -0.5)
    {
        _S1 = (i_uv_0.x) < 0.0;
    }
    else
    {
        _S1 = false;
    }
    if(_S1)
    {
        _S1 = (abs(i_uv_0.y)) < 0.25;
    }
    else
    {
        _S1 = false;
    }
    if(_S1)
    {
        discard;
    }
    return;
}
