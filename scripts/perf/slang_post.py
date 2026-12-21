# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the viewer's glow and FXAA input stages on a Windows GL 4.6 core context.

Run python scripts/perf/slang_post.py with NumPy installed. Both sides use
the actual screen triangle, clamp filtering, and the same offscreen targets.
"""
import ctypes as C

import numpy as np

from gl_test_context import (I, P, U, context, fn, get_string, gl, hdc, program,
                             user, use, window)
from slang_copy import FLOAT, LINEAR, NEAREST, RGBA, RGBA32F, ROOT, geometry, texture

RGBA8, RGBA16F = 0x8058, 0x881A
PASSES = (('glowcombine', 'glowCombine'), ('glowcombineFXAA', 'glowLuma'))


def programs(generated):
    original = ROOT / 'interface'
    vertex = (ROOT / 'slang/copyVertex.glsl').read_text(encoding='utf-8')
    result = []
    for legacy, name in PASSES:
        pair = (
            program([(stage, '#version 420\n' + (original / (legacy + suffix)).read_text(encoding='utf-8'))
                     for stage, suffix in ((0x8B31, 'V.glsl'), (0x8B30, 'F.glsl'))]),
            program([(0x8B31, vertex), (0x8B30, (generated / (name + '.glsl')).read_text(encoding='utf-8'))]),
        )
        for shader in pair:
            assert fn('glGetAttribLocation', I, U, C.c_char_p)(shader, b'position') == 0
            for index, sampler in enumerate((b'diffuseRect', b'emissiveRect')):
                loc = fn('glGetUniformLocation', I, U, C.c_char_p)(shader, sampler)
                if name == 'glowLuma' and index == 1:
                    assert loc < 0
                    continue
                assert loc >= 0
                if shader == pair[1]:
                    unit = I()
                    fn('glGetUniformiv', None, U, I, P)(shader, loc, C.byref(unit))
                    assert unit.value == index
        result.append(pair)
    return result


def source(rng, shape, fmt, filtering):
    w, h = shape
    pixels = rng.random((h, w, 4), dtype=np.float32)
    if fmt != RGBA8:
        pixels = pixels * 5 - 1
    # Pure blue distinguishes 0.144 from the more common 0.114.
    pixels[0, 0] = (0, 0, 1, 0.25)
    tex = texture(fmt, shape)
    fn('glTextureSubImage2D', None, U, I, I, I, I, I, U, U, P)(
        tex, 0, 0, 0, w, h, RGBA, FLOAT, pixels.ctypes.data)
    for param in (0x2800, 0x2801):
        fn('glTextureParameteri', None, U, U, I)(tex, param, filtering)
    return tex


def setup(index, shader, scene, glow, reverse):
    use(shader)
    # The viewer allocates channels from active uniforms. Exercise both orders.
    if index == 1:
        # Don't leave a previous render target visible on the unused channel.
        fn('glBindTextureUnit', None, U, U)(int(not reverse), 0)
    for slot, (sampler, tex) in enumerate(((b'diffuseRect', scene), (b'emissiveRect', glow))):
        if index == 1 and slot == 1:
            break
        unit = slot ^ int(reverse)
        loc = fn('glGetUniformLocation', I, U, C.c_char_p)(shader, sampler)
        fn('glUniform1i', None, I, I)(loc, unit)
        fn('glBindTextureUnit', None, U, U)(unit, tex)


def benchmark(draw, pair, index, scene, glow):
    # Interleave the reference and candidate. Read queries only after submission.
    rounds = 100
    queries = (U * (2 * rounds))()
    fn('glGenQueries', None, I, P)(len(queries), queries)
    begin = fn('glBeginQuery', None, U, U)
    end = fn('glEndQuery', None, U)
    elapsed = fn('glGetQueryObjectui64v', None, U, U, P)
    for i in range(-10, rounds):
        for j in (i % 2, 1 - i % 2):
            setup(index, pair[j], scene, glow, False)
            if i >= 0:
                begin(0x88BF, queries[2 * i + j])  # GL_TIME_ELAPSED
            draw(4, 0, 3)
            if i >= 0:
                end(0x88BF)
    timings = np.empty((rounds, 2))
    for k, query in enumerate(queries):
        ns = C.c_uint64()
        elapsed(query, 0x8866, C.byref(ns))
        timings.flat[k] = ns.value / 1e6
    fn('glDeleteQueries', None, I, P)(len(queries), queries)
    p50, p95 = np.percentile(timings, [50, 95], axis=0)
    print(f'{PASSES[index][1]} 1080p GPU ms, GLSL / Slang, {rounds} paired draws. '
          f'p50 {p50[0]:.5f} / {p50[1]:.5f}, p95 {p95[0]:.5f} / {p95[1]:.5f}')


def compare(generated):
    print('Core', get_string(0x1F02).decode())
    profile = I()
    fn('glGetIntegerv', None, U, P)(0x9126, C.byref(profile))
    assert profile.value & 1
    geometry()
    pairs = programs(generated)
    framebuffer = U()
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(framebuffer))
    fn('glBindFramebuffer', None, U, U)(0x8D40, framebuffer)
    draw = fn('glDrawArrays', None, U, I, I)
    read = fn('glReadPixels', None, I, I, I, I, U, U, P)
    clear = fn('glClearBufferfv', None, U, I, P)
    rng = np.random.default_rng(600)
    count = pixels = 0
    for shape, glow_size, fmt, glow_fmt, filtering in (
        ((1, 1), (1, 1), RGBA32F, RGBA32F, NEAREST),
        ((127, 65), (13, 61), RGBA32F, RGBA16F, LINEAR),
        ((231, 125), (512, 1), RGBA32F, RGBA8, NEAREST),
        ((801, 451), (512, 256), RGBA8, RGBA8, LINEAR),
        ((1920, 1080), (512, 512), RGBA8, RGBA16F, LINEAR),
    ):
        scene = source(rng, shape, fmt, filtering)
        glow = source(rng, glow_size, glow_fmt, filtering)
        target = texture(fmt, shape)
        attach = fn('glNamedFramebufferTexture', None, U, U, U, I)
        attach(framebuffer, 0x8CE0, target, 0)
        assert fn('glCheckFramebufferStatus', U, U)(0x8D40) == 0x8CD5
        fn('glViewport', None, I, I, I, I)(0, 0, *shape)
        actual = np.empty((2, shape[1], shape[0], 4), np.float32)
        for index, pair in enumerate(pairs):
            for reverse in (False, True):
                for j, shader in enumerate(pair):
                    setup(index, shader, scene, glow, reverse)
                    # Different clears also catch missing coverage on either side.
                    clear(0x1800, 0, (C.c_float * 4)(*([j] * 4)))
                    draw(4, 0, 3)
                    read(0, 0, *shape, RGBA, FLOAT, actual[j].ctypes.data)
                assert np.isfinite(actual).all()
                assert np.array_equal(*actual.view(np.uint32)), (shape, index, reverse)
                if shape == (1, 1):
                    expected = ((0, 0, 2, .5), (0, 0, 1, .144))[index]
                    np.testing.assert_allclose(actual[1, 0, 0], expected, rtol=0, atol=1e-7)
                count += 1
                pixels += shape[0] * shape[1]
            if shape == (1920, 1080):
                benchmark(draw, pair, index, scene, glow)
        # With DoF disabled the glow result becomes the FXAA input directly.
        # Reproduce the intermediate rounding in both normalized viewer targets.
        if fmt == RGBA8:
            fxaa = texture(fmt, shape)
            for param in (0x2800, 0x2801):
                fn('glTextureParameteri', None, U, U, I)(target, param, LINEAR)
            for j in (0, 1):
                attach(framebuffer, 0x8CE0, target, 0)
                setup(0, pairs[0][j], scene, glow, False)
                draw(4, 0, 3)
                attach(framebuffer, 0x8CE0, fxaa, 0)
                setup(1, pairs[1][j], target, glow, False)
                draw(4, 0, 3)
                read(0, 0, *shape, RGBA, FLOAT, actual[j].ctypes.data)
            assert np.array_equal(*actual.view(np.uint32)), (shape, 'combined')
            count += 1
            pixels += shape[0] * shape[1]
            fn('glDeleteTextures', None, I, P)(1, C.byref(U(fxaa)))
        fn('glDeleteTextures', None, I, P)(3, (U * 3)(scene, glow, target))
        assert fn('glGetError', U)() == 0
    print(f'PASS {count} pairs, {pixels:,} pixels, bit-identical post colour and alpha')


def run(generated=ROOT / 'slang'):
    attribs = (I * 7)(0x2091, 4, 0x2092, 6, 0x9126, 1, 0)
    core = fn('wglCreateContextAttribsARB', P, P, P, P)(hdc, None, attribs)
    assert core and gl.wglMakeCurrent(hdc, core)
    gl.wglDeleteContext(context)
    try:
        compare(generated)
    finally:
        gl.wglMakeCurrent(None, None)
        gl.wglDeleteContext(core)
        user.ReleaseDC(window, hdc)
        user.DestroyWindow(window)


if __name__ == '__main__':
    run()
