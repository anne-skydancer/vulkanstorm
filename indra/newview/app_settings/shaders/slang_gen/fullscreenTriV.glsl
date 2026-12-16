#version 460
// vkstorm-slang-sha256: d76c900dfcb6cae545fa0069a64870abe314ffbdff319e61095208839a4d2b1b
#define gl_VertexIndex gl_VertexID
#extension GL_ARB_shader_draw_parameters : require
layout(row_major) uniform;
layout(row_major) buffer;
layout(location = 0)
out vec2 entryPointParam_vsMain_uv_0;

struct VsOut_0
{
    vec4 pos_0;
    vec2 uv_0;
};

void main()
{
    vec2 uv_1 = vec2(float((uint(gl_VertexIndex - gl_BaseVertex) << 1) & 2U), float(uint(gl_VertexIndex - gl_BaseVertex) & 2U));
    VsOut_0 o_0;
    o_0.uv_0 = uv_1;
    o_0.pos_0 = vec4(uv_1 * 2.0 - 1.0, 0.0, 1.0);
    VsOut_0 _S1 = o_0;
    gl_Position = o_0.pos_0;
    entryPointParam_vsMain_uv_0 = _S1.uv_0;
    return;
}
