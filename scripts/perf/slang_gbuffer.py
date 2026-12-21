# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare G-buffer fragments on Windows OpenGL 4.6 core with NumPy.

Run python -B scripts/perf/slang_gbuffer.py. Both programs link the fixed
viewer vertex stages. Readbacks cover all viewer attachments and D24 depth.
GPU timings measure isolated draws on synthetic surfaces, excluding readback.
Add --negative-controls to check sensitivity to eight in-memory shader defects.
"""
import ctypes as C
import sys

import numpy as np

if not __debug__:
    raise RuntimeError('Run without -O so the GL context and comparison assertions are enabled')

if __name__ == '__main__':
    # Leave --opengl for gl_test_context.
    negative_controls = '--negative-controls' in sys.argv
    if negative_controls:
        sys.argv.remove('--negative-controls')

from gl_test_context import (I, P, S, U, context, fn, get_string, gl, hdc, program,
                             user, use, window)
from slang_copy import D24, DEPTH, F, FLOAT, LINEAR, NEAREST, RGBA, RGBA32F, ROOT, TRILINEAR, texture

VERTEX, FRAGMENT = 0x8B31, 0x8B30
RGBA8, RGB8, RGBA16, RGB10_A2, RGB16F = 0x8058, 0x8051, 0x805B, 0x8059, 0x881B
ATTACHMENT, FRAMEBUFFER = 0x8CE0, 0x8D40
SHAPE = (237, 135)
GENERATED = ROOT / 'slang/gbuffer'
ATTRIBUTES = (('position', 3), ('diffuse_color', 4), ('normal', 3), ('tangent', 4),
              ('texcoord0', 2), ('texcoord1', 2), ('texcoord2', 2), ('weight4', 4))


def programs(index, count, skin, mutation=None):
    pbr = index is None
    # LLShaderMgr emits 420 on this path, even on a GL 4.6 device.
    defines = ['#version 420', '#define GBUFFER_FLAG_HAS_ATMOS 0.34',
               '#define GBUFFER_FLAG_HAS_PBR 0.67', '#define MAX_JOINTS_PER_MESH_OBJECT 110']
    if skin:
        defines.append('#define HAS_SKIN 1')
    if count == 4:
        defines.append('#define HAS_EMISSIVE 1')
    if not pbr:
        defines.append(f'#define DIFFUSE_ALPHA_MODE {index & 3}')
        if index & 8:
            defines.append('#define HAS_NORMAL_MAP 1')
        if index & 4:
            defines.append('#define HAS_SPECULAR_MAP 1')

    def stage(kind, path):
        return kind, '\n'.join(defines) + '\n' + path.read_text(encoding='utf-8')

    vertices = [stage(VERTEX, ROOT / 'deferred' / ('pbropaqueV.glsl' if pbr else 'materialV.glsl'))]
    if skin:
        vertices.append(stage(VERTEX, ROOT / 'avatar/objectSkinV.glsl'))
    if pbr:
        vertices.append(stage(VERTEX, ROOT / 'deferred/textureUtilV.glsl'))
    original = ROOT / 'deferred/pbropaqueF.glsl' if pbr else ROOT.parent / 'class3/deferred/materialF.glsl'
    reference = [stage(FRAGMENT, f) for f in
                 (original, ROOT / 'deferred/globalF.glsl', ROOT / 'environment/srgbF.glsl')]
    name = f'pbr{count}' if pbr else f'legacy{index}_{count}'
    candidate = (GENERATED / f'{name}.glsl').read_text(encoding='utf-8')
    if mutation:
        before, after = mutation
        assert candidate.count(before) == 1, (name, 'stale negative control', before)
        candidate = candidate.replace(before, after)
    return program(vertices + reference), program(vertices + [(FRAGMENT, candidate)])


def geometry():
    # Opposite winding and tangent sign across the diagonal. Independent UVs,
    # signed scale, skin weights and varying tint expose misplaced bindings.
    points = []
    for i, (x, y) in enumerate(((-1, -1), (1, -1), (1, 1), (-1, -1), (-1, 1), (1, 1))):
        u, v = (x + 1) / 2, (y + 1) / 2
        # Alpha 1 on the first triangle keeps exact cutoff values intact.
        points.append((x, y, .21*x - .13*y, .7 + .25*x, .4 + .25*y, .23, 1 if i < 3 else .72 - .21*x,
                       .24*x, .29*y, .83, 1, .07, -.15*x, 1 if i < 3 else -1,
                       u, v, v, 1-u, 1-u, 1-v, .5 + .25*u, 1.5 - .25*u, 0, 0))
    data = np.array(points, np.float32)
    vao, vbo = U(), U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glCreateBuffers', None, I, P)(1, C.byref(vbo))
    fn('glNamedBufferStorage', None, U, S, P, U)(vbo, data.nbytes, data.ctypes.data, 0)
    fn('glVertexArrayVertexBuffer', None, U, U, U, S, I)(vao, 0, vbo, 0, data.strides[0])
    fn('glBindVertexArray', None, U)(vao)
    return vao


def maps():
    rng = np.random.default_rng(726)
    result = {}
    shape = (512, 256)
    for name in ('diffuseMap', 'bumpMap', 'specularMap', 'emissiveMap'):
        values = rng.random((*shape[::-1], 4), dtype=np.float32)
        if name == 'bumpMap':
            values[..., 2] = .7 + .3 * values[..., 2]
        else:
            values[:, ::8, :3] = [.04, .04045, .041]  # sRGB breakpoint
        # Probe both sides and exact equality at the legacy half-byte bias.
        values[:, ::4, 3] = .5 - 1/512
        values[:, 1::4, 3] = .5 - 1/512 - 1/65536
        values[:, 2::4, 3] = .5
        result[name] = texture(RGBA32F, shape, levels=10, pixels=values.ctypes.data)
    return result


def bind_geometry(shader, vao):
    fn('glBindVertexArray', None, U)(vao)
    offset = 0
    for name, length in ATTRIBUTES:
        loc = fn('glGetAttribLocation', I, U, C.c_char_p)(shader, name.encode())
        if loc >= 0:
            fn('glVertexArrayAttribFormat', None, U, U, I, U, C.c_ubyte, U)(vao, loc, length, FLOAT, 0, offset)
            fn('glVertexArrayAttribBinding', None, U, U, U)(vao, loc, 0)
            fn('glEnableVertexArrayAttrib', None, U, U)(vao, loc)
        offset += length * 4


def location(shader, name):
    loc = fn('glGetUniformLocation', I, U, C.c_char_p)(shader, name.encode())
    assert loc >= 0, (shader, name)
    return loc


def set_matrices(shader, skin):
    ident = np.eye(4, dtype=np.float32)
    for matrix in ('modelview_matrix', 'projection_matrix', 'texture_matrix0'):
        fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)(location(shader, matrix), 1, 0, ident.ctypes.data)
    if skin:
        palette = (F * 24)(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0,
                           .92, .36, 0, -.12, -.36, .92, 0, .11, 0, 0, 1, .33)
        fn('glUniformMatrix3x4fv', None, I, I, C.c_ubyte, P)(location(shader, 'matrixPalette'), 2, 0, palette)
    else:
        fn('glUniformMatrix3fv', None, I, I, C.c_ubyte, P)(location(shader, 'normal_matrix'), 1, 0,
                                                          (F * 9)(1, 0, 0, 0, 1, 0, 0, 0, 1))


def setup(shader, vao, sources, index, count, skin, case):
    use(shader)
    bind_geometry(shader, vao)
    set_matrices(shader, skin)

    pbr = index is None
    for unit, name in enumerate(('bumpMap', 'emissiveMap', 'diffuseMap', 'specularMap')):
        if ((name == 'bumpMap' and not (pbr or index & 8)) or
                (name == 'specularMap' and not (pbr or index & 4)) or
                (name == 'emissiveMap' and not (pbr and count == 4))):
            continue
        slot = (unit + case) % 4
        fn('glUniform1i', None, I, I)(location(shader, name), slot)
        fn('glBindTextureUnit', None, U, U)(slot, sources[name])
        param = fn('glTextureParameteri', None, U, U, I)
        param(sources[name], 0x2800, LINEAR if case else NEAREST)
        param(sources[name], 0x2801, TRILINEAR if case else NEAREST)
    scalar = fn('glUniform1f', None, I, F)
    vec4 = fn('glUniform4f', None, I, F, F, F, F)
    scalar(location(shader, 'mirror_flag'), int(case == 2))
    vec4(location(shader, 'clipPlane'), .75, .81, .3, -.06)
    if pbr or index & 3 == 2:
        scalar(location(shader, 'minimum_alpha'), (.5, 0, .24)[case])
    if pbr:
        scalar(location(shader, 'metallicFactor'), .78)
        scalar(location(shader, 'roughnessFactor'), .42)
        if count == 4:
            fn('glUniform3f', None, I, F, F, F)(location(shader, 'emissiveColor'), .54, 2.4, .82)
        transforms = [('base_color', 1, 0), ('normal', -1.35, .29), ('metallic_roughness', 1.7, -.1)]
        if count == 4:
            transforms.append(('emissive', .78, .35))
        for name, scale, angle in transforms:
            transform = (F * 8)(scale, 1, angle, 0, angle, .13, 0, 0)
            fn('glUniform4fv', None, I, I, P)(location(shader, f'texture_{name}_transform'), 2, transform)
    else:
        vec4(location(shader, 'specular_color'), .68, .47, .83, .67)
        scalar(location(shader, 'env_intensity'), .57)
        scalar(location(shader, 'emissive_brightness'), (0, 1, .35)[case])


def target(shape, count, hdr):
    # Same attachment types as llframe::Targets::allocateDeferred.
    formats = (RGBA8, RGBA8, RGBA16 if hdr else RGB10_A2, RGB16F if hdr else RGB8)
    fbo = U()
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(fbo))
    fn('glBindFramebuffer', None, U, U)(FRAMEBUFFER, fbo)
    slots = (U * count)(*range(ATTACHMENT, ATTACHMENT + count))
    images = (U * (count + 1))(*(texture(fmt, shape) for fmt in (*formats[:count], D24)))
    for slot, tex in zip((*slots, 0x8D00), images):
        fn('glNamedFramebufferTexture', None, U, U, U, I)(fbo, slot, tex, 0)
    fn('glNamedFramebufferDrawBuffers', None, U, I, P)(fbo, count, slots)
    assert fn('glCheckFramebufferStatus', U, U)(FRAMEBUFFER) == 0x8CD5
    fn('glViewport', None, I, I, I, I)(0, 0, *shape)
    return fbo, images


def release(fbo, images):
    fn('glDeleteFramebuffers', None, I, P)(1, C.byref(fbo))
    fn('glDeleteTextures', None, I, P)(len(images), images)


def capture(count):
    clear = fn('glClearBufferfv', None, U, I, P)
    for slot in range(count):
        clear(0x1800, slot, (F * 4)(.88, .99, .66, .12))
    clear(0x1801, 0, (F * 1)(1))
    fn('glDrawArrays', None, U, I, I)(4, 0, 6)
    read = fn('glReadPixels', None, I, I, I, I, U, U, P)
    z = np.empty(SHAPE[::-1], np.float32)
    color = np.empty((count, *SHAPE[::-1], 4), np.float32)
    read(0, 0, *SHAPE, DEPTH, FLOAT, z.ctypes.data)
    for slot, values in enumerate(color):
        fn('glReadBuffer', None, U)(ATTACHMENT + slot)
        read(0, 0, *SHAPE, RGBA, FLOAT, values.ctypes.data)
    assert not fn('glGetError', U)()
    assert np.isfinite(z).all() and np.isfinite(color).all()
    return z, color


def benchmark(pair, prepare, family):
    # Alternate reference-first and candidate-first. Query retrieval is deferred.
    buffers = target((1920, 1080), 4, True)
    rounds = 80
    queries = (U * (2 * rounds))()
    fn('glGenQueries', None, I, P)(len(queries), queries)
    begin = fn('glBeginQuery', None, U, U)
    end = fn('glEndQuery', None, U)
    draw = fn('glDrawArrays', None, U, I, I)
    for i in range(-10, rounds):
        for j in (i % 2, 1 - i % 2):
            prepare(pair[j])
            fn('glClearBufferfv', None, U, I, P)(0x1801, 0, (F * 1)(1))
            if i >= 0:
                begin(0x88BF, queries[2*i+j])
            draw(4, 0, 6)
            if i >= 0:
                end(0x88BF)
    elapsed = fn('glGetQueryObjectui64v', None, U, U, P)
    timings = np.empty((rounds, 2))
    for i, query in enumerate(queries):
        ns = C.c_uint64()
        elapsed(query, 0x8866, C.byref(ns))
        timings.flat[i] = ns.value / 1e6
    fn('glDeleteQueries', None, I, P)(len(queries), queries)
    release(*buffers)
    assert not fn('glGetError', U)()
    p50, p95 = np.percentile(timings, [50, 95], axis=0)
    print(f'{family}, 1080p static HDR, {rounds} paired draws, GLSL / Slang GPU ms, '
          f'p50 {p50[0]:.5f} / {p50[1]:.5f}, p95 {p95[0]:.5f} / {p95[1]:.5f}')


def check_sensitivity(vao, sources):
    # Require the expected attachment to change. Compiler and link errors fail
    # the test even when the candidate is deliberately incorrect.
    controls = (
        (None, 0, 'D24', ') < (minimum_alpha)', ') <= (minimum_alpha)'),
        (14, 0, 'D24', 'minimum_alpha - 0.001953125', 'minimum_alpha'),
        (None, 2, 'D24', 'plane_0.w) < 0.0', 'plane_0.w) > 0.0'),
        (None, 1, 2, 'if(gl_FrontFacing)', 'if(!gl_FrontFacing)'),
        (None, 0, 0, 'srgb_0 / 12.92000007629394531', 'srgb_0 / 1.292'),
        (None, 1, 2, '(normal_texcoord)', '(base_color_texcoord)'),
        (12, 1, 1, '(vary_texcoord2)', '(vary_texcoord1)'),
        (12, 1, 0, 'vertex_color.xyz', 'vertex_color.zyx'),
    )
    buffers = target(SHAPE, 4, True)
    for index, case, slot, before, after in controls:
        samples = []
        for shader in programs(index, 4, True, (before, after)):
            setup(shader, vao, sources, index, 4, True, case)
            depth, colors = capture(4)
            samples.append(depth if slot == 'D24' else colors[slot])
            use(0)
            fn('glDeleteProgram', None, U)(shader)
        assert not np.array_equal(*samples), ('undetected negative control', before)
    release(*buffers)
    print(f'PASS detected {len(controls)} negative controls')


def compare(controls=False):
    print('Core', get_string(0x1F02).decode())
    mask = I()
    fn('glGetIntegerv', None, U, P)(0x9126, C.byref(mask))
    assert mask.value & 1
    fn('glEnable', None, U)(0x0B71)  # Depth test
    fn('glDepthFunc', None, U)(0x0203)  # LEQUAL
    vao, sources = geometry(), maps()
    comparisons = writes = 0
    for index in [None] + [n for n in range(16) if n & 3 != 1]:
        for count in (3, 4):
            for skin in (False, True):
                pair = programs(index, count, skin)
                for hdr in (False, True):
                    buffers = target(SHAPE, count, hdr)
                    coverage = []
                    for case in range(3):
                        samples = []
                        for shader in pair:
                            setup(shader, vao, sources, index, count, skin, case)
                            samples.append(capture(count))
                        context_id = index, count, skin, hdr, case
                        (z, colors), (z2, colors2) = samples
                        assert np.array_equal(z, z2), (context_id, 'D24', np.count_nonzero(z != z2))
                        for slot, (a, b) in enumerate(zip(colors, colors2)):
                            assert np.array_equal(a, b), (context_id, slot, np.count_nonzero(a != b),
                                                          np.abs(a - b).max())
                        coverage.append(np.count_nonzero(z < 1))
                        writes += coverage[-1]
                        comparisons += 1
                    assert 0 < coverage[2] < coverage[1], (context_id, 'mirror clip', coverage)
                    if index is None or index & 3 == 2:
                        assert 0 < coverage[0] < coverage[1], (context_id, 'mask', coverage)
                    release(*buffers)
                if count == 4 and not skin and index in (None, 12):
                    family = 'PBR' if index is None else 'legacy normal + specular'
                    benchmark(pair, lambda s: setup(s, vao, sources, index, 4, False, 1), family)
                use(0)
                for shader in pair:
                    fn('glDeleteProgram', None, U)(shader)
    pixels = comparisons * SHAPE[0] * SHAPE[1]
    print(f'PASS {comparisons} exact MRT and D24 pairs, {pixels:,} pixels, {writes:,} depth writes')
    if controls:
        check_sensitivity(vao, sources)


def run(compare=compare):
    attribs = (I * 7)(0x2091, 4, 0x2092, 6, 0x9126, 1, 0)
    core = fn('wglCreateContextAttribsARB', P, P, P, P)(hdc, None, attribs)
    assert core and gl.wglMakeCurrent(hdc, core)
    gl.wglDeleteContext(context)
    try:
        compare()
    finally:
        gl.wglMakeCurrent(None, None)
        gl.wglDeleteContext(core)
        user.ReleaseDC(window, hdc)
        user.DestroyWindow(window)


if __name__ == '__main__':
    run(lambda: compare(negative_controls))
