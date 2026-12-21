# SPDX-License-Identifier: GPL-3.0-or-later
"""WGL 4.6. Compare the shipped lamp vertices against split PBR positions on six cube faces."""
import ctypes as C
import math
from pathlib import Path
from gl_test_context import I, P, S, U, context, fn, gl, hdc, program, use, user, window
from slang_world import precompose

HERE = Path(__file__).resolve().parents[2] / 'indra/newview/app_settings/shaders/class1'
F = C.c_float
SIDE = 512
VERT = 0x8B31
PREFIX = '#version 460 core\n'
AXES = ((1, 0, 0), (-1, 0, 0), (0, 1, 0), (0, -1, 0), (0, 0, 1), (0, 0, -1))


def stage(name):
    return (HERE / name).read_text(encoding='utf-8')


def link(vertex, *helpers):
    shader = program([(VERT, v) for v in (vertex, *helpers)] +
                     [(0x8B30, PREFIX + 'void main() {}')])
    fn('glBindAttribLocation', None, U, U, C.c_char_p)(shader, 0, b'position')
    output = C.c_char_p(b'gl_Position')
    fn('glTransformFeedbackVaryings', None, U, I, P, U)(shader, 1, C.byref(output), 0x8C8C)
    fn('glLinkProgram', None, U)(shader)
    status = I()
    fn('glGetProgramiv', None, U, U, P)(shader, 0x8B82, C.byref(status))
    assert status.value
    return shader


def scene(axis, altitude):
    # Right-handed cube views, up pointing to -Y except at the two poles.
    up = (0, 0, axis[1]) if axis[1] else (0, -1, 0)
    right = tuple(axis[j]*up[k]-axis[k]*up[j] for j, k in ((1, 2), (2, 0), (0, 1)))
    center = (107.125, 97.3125, altitude)
    rows = (right, up, tuple(-x for x in axis))
    view = (F * 16)(*(x for col in zip(*rows) for x in (*col, 0)),
                    *(-sum(a*b for a, b in zip(row, center)) for row in rows), 1)
    n, f = .075, 49.0
    projection = (F * 16)(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -(f+n)/(f-n), -1, 0, 0, -2*n*f/(f-n), 0)
    vertices = []
    for distance in (13.73, 4.79, 1.327):
        for x, y in ((-1, -1), (1, -1), (1, 1), (-1, -1), (1, 1), (-1, 1)):
            scale = (.48 + .035*distance) * distance
            vertices.extend(center[i] + scale*(x*right[i] + y*up[i])
                            + distance*(1 + x*.047 + y*.031)*axis[i] for i in range(3))
    return view, projection, (F * len(vertices))(*vertices)


def check():
    helper = PREFIX + stage('deferred/textureUtilV.glsl')
    index = PREFIX + 'void passTextureIndex() {}'
    oracle = link(PREFIX + stage('deferred/pbropaqueV.glsl'), helper)
    control = link(PREFIX + stage('deferred/shadowV.glsl'))
    shaders = {}
    for layout in ('Solid', 'Tree', 'Mask', 'PBR'):
        helpers = {'PBR': (index, helper), 'Mask': (index,)}.get(layout, ())
        shaders[layout] = link(stage('slang/lamp/local' + layout + '.glsl'), *helpers)

    vao, vbo, result, fbo, tex = (U() for _ in range(5))
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glBindVertexArray', None, U)(vao)
    fn('glCreateBuffers', None, I, P)(1, C.byref(vbo))
    fn('glCreateBuffers', None, I, P)(1, C.byref(result))
    storage = fn('glNamedBufferStorage', None, U, S, P, U)
    storage(vbo, 18*12, None, 0x0100)
    storage(result, 18*16, None, 0x0100)
    fn('glBindBufferBase', None, U, U, U)(0x8C8E, 0, result)
    fn('glBindBuffer', None, U, U)(0x8892, vbo)
    fn('glEnableVertexAttribArray', None, U)(0)
    fn('glVertexAttribPointer', None, U, I, U, U, I, P)(0, 3, 0x1406, 0, 12, None)
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(fbo))
    fn('glBindFramebuffer', None, U, U)(0x8D40, fbo)
    fn('glDrawBuffer', None, U)(0)
    fn('glReadBuffer', None, U)(0)
    fn('glViewport', None, I, I, I, I)(0, 0, SIDE, SIDE)
    fn('glEnable', None, U)(0x0B71)
    upload = fn('glNamedBufferSubData', None, U, S, S, P)

    def capture(shader):
        use(shader)

        def matrix(name, data):
            loc = fn('glGetUniformLocation', I, U, C.c_char_p)(shader, name)
            assert loc >= 0
            fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)(loc, 1, 0, data)

        if shader == control:
            matrix(b'modelview_projection_matrix', precompose(projection, view))
        else:
            matrix(b'modelview_matrix', view)
            matrix(b'projection_matrix', projection)
        upload(result, 0, 18*16, b'\xff' * (18*16))
        fn('glClear', None, U)(0x0100)
        fn('glBeginTransformFeedback', None, U)(4)
        fn('glDrawArrays', None, U, I, I)(4, 0, 18)
        fn('glEndTransformFeedback', None)()
        pos, z = (F * 72)(), (F * (SIDE*SIDE))()
        fn('glGetNamedBufferSubData', None, U, S, S, P)(result, 0, 18*16, pos)
        fn('glReadPixels', None, I, I, I, I, U, U, P)(0, 0, SIDE, SIDE, 0x1902, 0x1406, z)
        assert not fn('glGetError', U)() and all(map(math.isfinite, pos)) and z[SIDE*SIDE//2+SIDE//2] < 1
        return bytes(pos), bytes(z)

    count = control_clip = control_depth = 0
    for fmt in (0x81A6, 0x8CAC):  # D24, D32F
        fn('glCreateTextures', None, U, I, P)(0x0DE1, 1, C.byref(tex))
        fn('glTextureStorage2D', None, U, I, U, I, I)(tex, 1, fmt, SIDE, SIDE)
        fn('glNamedFramebufferTexture', None, U, U, U, I)(fbo, 0x8D00, tex, 0)
        assert fn('glCheckFramebufferStatus', U, U)(0x8D40) == 0x8CD5
        for altitude in (0., 3576.234375):
            for axis in AXES:
                view, projection, vertices = scene(axis, altitude)
                upload(vbo, 0, C.sizeof(vertices), vertices)
                reference = capture(oracle)
                for name, shader in shaders.items():
                    pos, z = capture(shader)
                    assert pos == reference[0], ('clip', fmt, altitude, axis, name)
                    assert z == reference[1], ('depth', fmt, altitude, axis, name)
                    count += 1
                if altitude:
                    pos, z = capture(control)
                    control_clip += pos != reference[0]
                    control_depth += z != reference[1]
        fn('glDeleteTextures', None, I, P)(1, C.byref(tex))
    assert control_clip and control_depth, 'negative control insensitive'
    print(f'PASS {count} comparisons, {18*count:,} clip positions and {count*SIDE*SIDE:,} depth samples exact')
    print(f'Old precomposed control at altitude differs in {control_clip}/12 clip and {control_depth}/12 depth cases')


if __name__ == '__main__':
    core = fn('wglCreateContextAttribsARB', P, P, P, P)(hdc, None, (I * 7)(0x2091, 4, 0x2092, 6, 0x9126, 1, 0))
    assert core and gl.wglMakeCurrent(hdc, core)
    gl.wglDeleteContext(context)
    try:
        check()
    finally:
        gl.wglMakeCurrent(None, None)
        gl.wglDeleteContext(core)
        user.ReleaseDC(window, hdc)
        user.DestroyWindow(window)
