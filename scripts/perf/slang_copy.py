# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare checked-in Slang stages to both viewer copies on Windows GL 4.6 core."""
import ctypes as C
from pathlib import Path

from gl_test_context import (I, P, S, U, context, fn, get_string, gl, hdc, program,
                             user, use, window)


ROOT = Path(__file__).resolve().parents[2] / 'indra/newview/app_settings/shaders/class1'
F = C.c_float
RGBA, FLOAT, DEPTH = 0x1908, 0x1406, 0x1902
RGBA32F, D24, D32F = 0x8814, 0x81A6, 0x8CAC
NEAREST, LINEAR, TRILINEAR = 0x2600, 0x2601, 0x2703
SOURCE = (127, 65)


def create_programs(with_depth):
    vertex = 0x8B31
    fragment = 0x8B30
    define = '#define COPY_DEPTH 1\n' if with_depth else ''
    original = program([
        (vertex, '#version 420\n' + (ROOT / 'interface/copyV.glsl').read_text()),
        (fragment, '#version 420\n' + define + (ROOT / 'interface/copyF.glsl').read_text()),
    ])
    replacement = program([
        (vertex, (ROOT / 'slang/copyVertex.glsl').read_text()),
        (fragment, (ROOT / 'slang' / ('copyDepth.glsl' if with_depth else 'copyColor.glsl')).read_text()),
    ])
    for shader in (original, replacement):
        assert fn('glGetAttribLocation', I, U, C.c_char_p)(shader, b'position') == 0
        location = fn('glGetUniformLocation', I, U, C.c_char_p)
        assert location(shader, b'diffuseMap') >= 0
        assert (location(shader, b'depthMap') >= 0) == with_depth
    return original, replacement


def texture(format_, shape, levels=1, pixels=None):
    name = U()
    fn('glCreateTextures', None, U, I, P)(0x0DE1, 1, C.byref(name))
    fn('glTextureStorage2D', None, U, I, U, I, I)(name, levels, format_, *shape)
    if pixels is not None:
        layout = RGBA if format_ == RGBA32F else DEPTH
        fn('glTextureSubImage2D', None, U, I, I, I, I, I, U, U, P)(
            name, 0, 0, 0, *shape, layout, FLOAT, pixels)
        if levels > 1:
            fn('glGenerateTextureMipmap', None, U)(name)
        for parameter in (0x2802, 0x2803):
            fn('glTextureParameteri', None, U, U, I)(name, parameter, 0x812F)  # clamp to edge
    return name.value


def geometry():
    vao, vbo = U(), U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glCreateBuffers', None, I, P)(1, C.byref(vbo))
    points = (F * 21)(-1, -1, 0, 3, -1, 0, -1, 3, 0,
                      -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0)
    fn('glNamedBufferStorage', None, U, S, P, U)(vbo, C.sizeof(points), points, 0)
    fn('glVertexArrayVertexBuffer', None, U, U, U, S, I)(vao, 0, vbo, 0, 12)
    fn('glVertexArrayAttribFormat', None, U, U, I, U, C.c_ubyte, U)(vao, 0, 3, FLOAT, 0, 0)
    fn('glEnableVertexArrayAttrib', None, U, U)(vao, 0)
    fn('glBindVertexArray', None, U)(vao)


def run():
    print('Core', get_string(0x1F02).decode())
    mask = I()
    fn('glGetIntegerv', None, U, P)(0x9126, C.byref(mask))
    assert mask.value & 1
    geometry()
    programs = {depth: create_programs(depth) for depth in (False, True)}
    count = SOURCE[0] * SOURCE[1]
    color = (F * (4 * count))(*(((i * 43) % 161 - 13) / 53 for i in range(4 * count)))
    depth = (F * count)(*(((i * 53) % 257) / 256 for i in range(count)))
    src = texture(RGBA32F, SOURCE, levels=7, pixels=color)
    z = texture(D32F, SOURCE, pixels=depth)
    framebuffer = U()
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(framebuffer))
    fn('glBindFramebuffer', None, U, U)(0x8D40, framebuffer)
    fn('glEnable', None, U)(0x0B71)  # depth test
    fn('glDepthFunc', None, U)(0x0207)  # always
    param = fn('glTextureParameteri', None, U, U, I)
    read = fn('glReadPixels', None, I, I, I, I, U, U, P)
    mask_color = fn('glColorMask', None, *([C.c_ubyte] * 4))
    uniform = fn('glGetUniformLocation', I, U, C.c_char_p)
    clear = fn('glClearBufferfv', None, U, I, P)
    checked = pixels = 0
    for z_format in (D24, D32F):
        for shape in (SOURCE, (1, 1), (32, 19), (204, 127)):
            size = shape[0] * shape[1]
            targets = (U * 2)(texture(RGBA32F, shape), texture(z_format, shape))
            for attachment, name in zip((0x8CE0, 0x8D00), targets):
                fn('glNamedFramebufferTexture', None, U, U, U, I)(framebuffer, attachment, name, 0)
            assert fn('glCheckFramebufferStatus', U, U)(0x8D40) == 0x8CD5
            fn('glViewport', None, I, I, I, I)(0, 0, *shape)
            for filtering in (NEAREST, LINEAR, TRILINEAR):
                for tex in (src, z):
                    param(tex, 0x2801, filtering)
                    param(tex, 0x2800, NEAREST if filtering == NEAREST else LINEAR)
                for draw in ((4, 0, 3), (5, 3, 4)):
                    for copy_depth, write_color, reverse in (
                            (False, True, False), (True, True, False),
                            (True, True, True), (True, False, True)):
                        pair = []
                        for prog in programs[copy_depth]:
                            use(prog)
                            for unit, name, tex in ((int(reverse), b'diffuseMap', src),
                                                    (int(not reverse), b'depthMap', z)):
                                fn('glBindTextureUnit', None, U, U)(unit, tex)
                                fn('glUniform1i', None, I, I)(uniform(prog, name), unit)
                            mask_color(1, 1, 1, 1)
                            fn('glDepthMask', None, C.c_ubyte)(1)
                            clear(0x1800, 0, (F * 4)(-5, -5, -5, -5))
                            clear(0x1801, 0, (F * 1)(0.75))
                            mask_color(*([write_color] * 4))
                            fn('glDepthMask', None, C.c_ubyte)(copy_depth)
                            fn('glDrawArrays', None, U, I, I)(*draw)
                            c, d = (F * (size * 4))(), (F * size)()
                            read(0, 0, *shape, RGBA, FLOAT, c)
                            read(0, 0, *shape, DEPTH, FLOAT, d)
                            assert fn('glGetError', U)() == 0
                            assert (c[0] != -5) == write_color
                            if size > 1:
                                assert (d[0] != d[-1]) == copy_depth
                            pair.append((bytes(c), bytes(d)))
                        assert pair[0] == pair[1], (z_format, shape, filtering, draw, copy_depth, write_color, reverse)
                        checked += 1
                        pixels += size
            fn('glDeleteTextures', None, I, P)(2, targets)
    print(f'{checked} pairs, {pixels} pixels, byte-identical RGBA32F and depth readbacks')


if __name__ == '__main__':
    attribs = (I * 7)(0x2091, 4, 0x2092, 6, 0x9126, 1, 0)
    core = fn('wglCreateContextAttribsARB', P, P, P, P)(hdc, None, attribs)
    assert core and gl.wglMakeCurrent(hdc, core)
    gl.wglDeleteContext(context)
    try:
        run()
    finally:
        gl.wglMakeCurrent(None, None)
        gl.wglDeleteContext(core)
        user.ReleaseDC(window, hdc)
        user.DestroyWindow(window)
