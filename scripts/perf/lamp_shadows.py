# SPDX-License-Identifier: GPL-3.0-or-later
"""Offscreen Windows GL check of the shipped point and spot lighting programs.

Use actual receiver, BRDF, depth reconstruction and G-buffer helpers. A plane
at z=-4 receives light from the eye. Each cube face has a distinct coverage.
"""
import ctypes as C
from pathlib import Path
import re
import runpy

import numpy as np


VIEW = Path(__file__).resolve().parents[2] / "indra/newview"
SHADERS = VIEW / "app_settings/shaders"
SIDE, W = 544, 16
U, I, F, P = C.c_uint, C.c_int, C.c_float, C.c_void_p
VERT, FRAG = 0x8B31, 0x8B30
FLOAT, RGBA, DEPTH = 0x1406, 0x1908, 0x1902


def corner_visibility(spot):
    """Direct 16-texel reference for a 1/8-covered corner. The other seven hits are behind."""
    coord = ((np.arange(W) + .5) * 2 / W - 1) * .05
    x, y = np.meshgrid(coord, coord)
    sine = np.sqrt(1 - 16 / (16 + x*x + y*y))
    depth = 4 - sine * 4 / (.9*SIDE if spot else 256)

    def covered(pixel):
        base = np.floor(pixel)
        t = pixel - base
        s = 1 - t
        weights = (s**3, 4-6*t*t+3*t**3, 4-6*s*s+3*s**3, t**3)
        return sum(w * (base + i >= SIDE/2) for i, w in enumerate(weights, -1)) / 6

    u = covered(271.5 + x * (512*.9 if spot else 256) / depth)
    v = covered(271.5 + y * (512*1.3 if spot else 256) / depth)
    t = u * v
    return (1 - t*t*(2-t)/8)[:, :, None]


def programs(ctx):
    """Match the viewer's separate GLSL 420 objects and Slang-generated 460 stages."""
    caster = (VIEW / 'llproxyslang.inl').read_text(encoding='utf-8')
    parts = dict(re.findall(r'char (\w+)\[\]=R"PROXY\((.*?)\)PROXY";', caster, re.S))
    for v, f in [('cast', 'depth'), ('screen', 'resolve')]:
        ctx['program']([(VERT, parts[v]), (FRAG, parts[f])])
    manager = (VIEW.parent / 'llrender/llshadermgr.cpp').read_text(encoding='utf-8')
    fit = (VIEW / 'llshadowcascadefit.h').read_text(encoding='utf-8')
    header = '#version 420\n#define HAS_EMISSIVE 1\n#define SUN_SHADOW 1\n'
    header += '\n'.join(re.findall(r'emplace_back\("((?:#define \w*GBUFFER_FLAG|struct GBufferInfo).*?)\\n"\);',
                                  manager)) + '\n'
    header += ''.join(f'#define {k} {v}\n' for k, v in
                      re.findall(r'constexpr float (SHADOW_[A-Z_]+) = ([\d.]+)f;', fit))

    def source(name, defs=''):
        for level in (3, 2, 1):
            path = SHADERS / f'class{level}' / (name + '.glsl')
            if path.exists():
                prefix = header.replace('#version 420', '#version 460') if name.startswith('deferred/packet') else header
                return prefix + defs + path.read_text(encoding='utf-8')
        raise FileNotFoundError(name)

    shared = [(FRAG, source('deferred/shadowUtil', '#define SHADOW_COMMON_ONLY\n#define SHADOW_COMMON\n'))]
    shared += [(FRAG, source(x)) for x in ('deferred/globalF', 'deferred/gbufferUtil',
                                            'environment/srgbF', 'deferred/deferredUtil')]
    for spot, fullscreen, private in ((False, False, True), (True, False, True),
                                       (True, True, True), (True, True, False)):
        vertex = 'multiPointLightV' if fullscreen else ('pointLightV' if spot else 'proxyPointV')
        fragment = 'spotLightF' if spot else 'proxyPointF'
        defines = '#define PROJECTOR_SHADOW_POOL 1\n'
        if fullscreen:
            defines += '#define MULTI_SPOTLIGHT 1\n'
        if private:
            # The instanced test in point_shadow_gl.py controls its G-buffer.
            # Link each packet variant here with the complete viewer helpers
            # as well, including the mixed GLSL 420/460 object interface.
            shader = 'packetSpotF' if spot else 'packetPointF'
            flags = defines + '#define PROXY_LAMP 1\n#define PACKET_LAMP 1\n'
            packet = ctx['program'](shared + [(FRAG, source('deferred/packetLampF')),
                                               (VERT, source('deferred/packetLightV', flags)),
                                               (FRAG, source('deferred/' + shader, flags))])
            gl = ctx['fn']
            loc = gl('glGetUniformLocation', I, U, C.c_char_p)
            for name in (b'lampData[0]', b'lampData[351]', b'proj_shadow_atlas', b'proxyMap_0'):
                assert loc(packet, name) >= 0, name
            unit = I()
            gl('glGetUniformiv', None, U, I, P)(packet, loc(packet, b'proxyMap_0'), C.byref(unit))
            assert unit.value == 23
            gl('glDeleteProgram', None, U)(packet)
        utility = 'proxyLampF' if private else 'shadowStochasticUtil'
        prog = ctx['program'](shared + [(FRAG, source('deferred/' + utility)),
                                       (VERT, source('deferred/' + vertex, defines)),
                                       (FRAG, source('deferred/' + fragment, defines))])
        yield prog, spot, fullscreen, private


def run(ctx):
    gl = ctx['fn']

    def name(create):
        value = U()
        create(1, C.byref(value))
        return value.value

    def texture(unit, fmt, array=False):
        tex = U()
        gl('glCreateTextures', None, U, I, P)(0x8C1A if array else 0x0DE1, 1, C.byref(tex))
        if array:
            gl('glTextureStorage3D', None, U, I, U, I, I, I)(tex, 1, fmt, SIDE, SIDE, 6)
        else:
            width = SIDE if unit == 0 else W
            gl('glTextureStorage2D', None, U, I, U, I, I)(tex, 1, fmt, width, width)
        for key in (0x2800, 0x2801):
            gl('glTextureParameteri', None, U, U, I)(tex, key, 0x2600)
        gl('glBindTextureUnit', None, U, U)(unit, tex)
        return tex

    clear = gl('glClearTexImage', None, U, I, U, U, P)
    clear_face = gl('glClearTexSubImage', None, U, I, I, I, I, I, I, I, U, U, P)
    atlas, normal, words = texture(0, 0x8CAC), texture(1, 0x8814), texture(23, 0x8236, True)
    clear(texture(2, 0x8814), 0, RGBA, FLOAT, (F * 4)(1, 1, 1, 1))
    clear(texture(3, 0x8814), 0, RGBA, FLOAT, (F * 4)(.2, .5, .2, .1))
    output = texture(4, 0x8814)
    fb = name(gl('glCreateFramebuffers', None, I, P))
    gl('glNamedFramebufferTexture', None, U, U, U, I)(fb, 0x8CE0, output, 0)
    gl('glBindFramebuffer', None, U, U)(0x8D40, fb)
    gl('glViewport', None, I, I, I, I)(0, 0, W, W)
    vao = name(gl('glCreateVertexArrays', None, I, P))
    gl('glBindVertexArray', None, U)(vao)
    buf = name(gl('glCreateBuffers', None, I, P))
    points = (F * 9)(-1, -1, 0, 3, -1, 0, -1, 3, 0)
    gl('glNamedBufferStorage', None, U, C.c_ssize_t, P, U)(buf, C.sizeof(points), points, 0)
    gl('glBindBuffer', None, U, U)(0x8892, buf)
    rgba = np.empty((W, W, 4), dtype='f4')
    k = 12 / (12 - .05)
    narrow = np.array([[.9, 0, -.5, 0], [0, 1.3, -.5, 0], [0, 0, -k, -k * .05], [0, 0, -1, 0]])
    stock_comparison = {}
    checks = 0

    for program, spot, fullscreen, private in programs(ctx):
        def loc(key):
            return gl('glGetUniformLocation', I, U, C.c_char_p)(program, key.encode())

        def uniform(key, *values):
            size = len(values)
            gl(f'glUniform{size}f', None, I, *([F] * size))(loc(key), *values)

        def matrix(key, values):
            data = np.ascontiguousarray(values, dtype='f4')
            gl('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)(loc(key), 1, 1, data.ctypes.data)

        def draw():
            clear(output, 0, RGBA, FLOAT, (F * 4)(-1, -1, -1, -1))
            gl('glDrawArrays', None, U, I, I)(4, 0, 3)
            gl('glGetTextureImage', None, U, I, U, U, I, P)(output, 0, RGBA, FLOAT, rgba.nbytes, rgba.ctypes.data)
            assert gl('glGetError', U)() == 0 and np.isfinite(rgba).all()
            return rgba[:, :, :3].copy()

        ctx['use'](program)
        position = gl('glGetAttribLocation', I, U, C.c_char_p)(program, b'position')
        gl('glVertexAttribPointer', None, U, I, U, C.c_ubyte, I, P)(position, 3, FLOAT, 0, 0, None)
        gl('glEnableVertexAttribArray', None, U)(position)
        if private:
            for field in ('proj_shadow_matrix', 'proj_shadow_atlas', 'proj_shadow_idx',
                          'proj_shadow_cells[0]', 'proxyBounds[0]', 'proxyBounds[5]', 'proxyFar'):
                assert loc(field) >= 0, field
            unit = I()
            gl('glGetUniformiv', None, U, I, P)(program, loc('proxyMap_0'), C.byref(unit))
            assert unit.value == 23
        set_int = gl('glUniform1i', None, I, I)
        for field, unit in {'normalMap': 1, 'projectionMap': 2, 'diffuseRect': 2,
                            'specularRect': 3, 'lightFunc': 2, 'proj_shadow_atlas': 0}.items():
            set_int(loc(field), unit)
        uniform('screen_res', W, W)
        uniform('color', .2, .4, .6)
        uniform('proj_lod', 1)
        uniform('proj_range', 12)
        uniform('proj_n', 0, 0, -1)
        uniform('proj_shadow_tile', 0, 0, SIDE, 1 / SIDE)
        uniform('proj_shadow_light_size', .02, .02)
        for face in range(6):
            uniform(f'proj_shadow_cells[{face}]', 0, 0, SIDE, 512)
        matrix('modelview_matrix', np.eye(4))
        matrix('modelview_projection_matrix', np.diag([1/12, 1/12, 1, 1]))
        inv = np.diag([.05, .05, 0, 1])
        inv[2, 3] = -4
        matrix('inv_proj', inv)
        matrix('proj_mat', narrow)
        for flag in (.34, .67):
            clear(normal, 0, RGBA, FLOAT, (F * 4)(.5, .5, 0, flag))
            for face in ([6] if spot else range(6)):
                view = np.eye(4)
                if face in (1, 2, 3, 4):
                    axis = (face - 1) // 2
                    view[axis, axis] = view[2, 2] = 0
                    view[2, axis] = 1 if face % 2 else -1
                    view[axis, 2] = -view[2, axis]
                if face == 5:
                    view[0, 0] = view[2, 2] = -1
                matrix('proj_shadow_matrix', narrow if spot else view)
                uniform('proj_shadow_grid', *((1, 1, 0, int(private)) if spot else (-1, .05, 12, 16)))
                uniform('size', 12)
                set_int(loc('proj_shadow_idx'), -1)
                lit = draw()
                assert np.all(lit > 0), (spot, fullscreen, flag, lit.min())
                set_int(loc('proj_shadow_idx'), 0)
                for case, fixed, dist, reach, bound in [
                    ('covered', 1, 2, 12, SIDE), ('behind', 1, 6, 12, SIDE),
                    ('blocked', .2, 2, 12, SIDE), ('inactive', 1, 2, 0, SIDE), ('expired', 1, 2, 12, 0),
                    ('corner', 1, 2, 12, SIDE)]:
                    clear(atlas, 0, DEPTH, FLOAT, C.byref(F(fixed)))
                    if case == 'corner':
                        clear(words, 0, 0x8D94, 0x1405, C.byref(U(0)))
                        word = U((7 << 28) | (1 << 24) | (2048 << 12) | 682)
                        clear_face(words, 0, 272, 272, 0, 272, 272, 6, 0x8D94, 0x1405, C.byref(word))
                    else:
                        for layer in range(6):
                            word = U(((layer+1) << 24) | round(dist * 4095 / 12))
                            clear_face(words, 0, 0, 0, layer, SIDE, SIDE, 1, 0x8D94, 0x1405, C.byref(word))
                    uniform('proxyFar', reach)
                    # A declined caster allocation leaves the receiver linked
                    # with no array on the private unit. Its inactive draw is legal.
                    gl('glBindTextureUnit', None, U, U)(23, words if reach else 0)
                    bounds = (I * 24)(*([0, 0, bound, bound] * 6))
                    gl('glUniform4iv', None, I, I, P)(loc('proxyBounds[0]'), 6, bounds)
                    occlusion = ((face % 6) + 1) / 8 if case == 'covered' and private else 0
                    visibility = 0 if case == 'blocked' else 1 - occlusion
                    if case == 'corner' and private:
                        visibility = corner_visibility(spot)
                    for size in ([12] if spot else [12, -12]):
                        uniform('size', size)
                        result = draw()
                        assert np.allclose(result, lit * visibility, rtol=2e-5, atol=2e-6), (
                            case, size, spot, flag, face, np.max(np.abs(result - lit * visibility)))
                        if spot and fullscreen and case in ('inactive', 'blocked'):
                            if private:
                                stock_comparison[case, flag] = result
                            else:
                                assert np.array_equal(stock_comparison[case, flag], result)
                        checks += 1
    print(f'{checks} point/spot receiver draws passed. All six faces, both materials and fullscreen paths.')


if __name__ == '__main__':
    context = runpy.run_path(str(Path(__file__).with_name('gl_test_context.py')))
    try:
        run(context)
    finally:
        context['gl'].wglMakeCurrent(None, None)
        context['gl'].wglDeleteContext(context['context'])
        context['user'].ReleaseDC(context['window'], context['hdc'])
        context['user'].DestroyWindow(context['window'])
