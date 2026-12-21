# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare all six simple G-buffer families on Windows OpenGL 4.6 core.

Run python -B scripts/perf/slang_simple.py with NumPy installed. Both sides
link the viewer vertex shaders, including skinning and texture index helpers.
"""
import ctypes as C

import numpy as np

from gl_test_context import I, P, S, U, fn, program, use
from slang_copy import F, LINEAR, NEAREST, ROOT, TRILINEAR
from slang_gbuffer import (FRAGMENT, GENERATED, SHAPE, VERTEX, benchmark, bind_geometry,
                           capture, geometry, location, maps, release, run, set_matrices, target)


PASSES = (
    ('avatarEyes', 'diffuse'),
    ('diffuse', 'diffuseAlphaMask'),
    ('diffuseNoColor', 'diffuseAlphaMaskNoColor'),
    ('bump', 'bump'),
    ('diffuse', 'diffuseIndexed'),
    ('diffuse', 'diffuseAlphaMaskIndexed'),
)


def indexed_lookup():
    # LLShaderMgr::loadShaderFile emits this four-sampler lookup on NVIDIA.
    samplers = ''.join(f'uniform sampler2D tex{i};\n' for i in range(4))
    cases = 'else '.join(f'if (vary_texture_index == {i}) {{ return texture(tex{i}, uv); }}\n'
                         for i in range(4))
    return (samplers + 'flat in int vary_texture_index;\nvec4 diffuseLookup(vec2 uv) {\n' +
            cases + 'return vec4(1, 0, 1, 1);\n}\n')


def programs(index, count, skin):
    vertex, fragment = PASSES[index]
    defines = '#version 420\n#define GBUFFER_FLAG_HAS_ATMOS 0.34\n'
    if skin:
        defines += '#define HAS_SKIN 1\n#define MAX_JOINTS_PER_MESH_OBJECT 110\n'
    if count == 4:
        defines += '#define HAS_EMISSIVE 1\n'

    def stage(kind, path, extra=''):
        return kind, defines + extra + (ROOT / path).read_text(encoding='utf-8')

    vertices = [stage(VERTEX, f'deferred/{vertex}V.glsl')]
    if vertex == 'diffuse':
        helper = 'indexedTexture' if index >= 4 else 'nonindexedTexture'
        vertices.append(stage(VERTEX, f'objects/{helper}V.glsl'))
    if skin:
        vertices.append(stage(VERTEX, 'avatar/objectSkinV.glsl'))
    reference = [stage(FRAGMENT, f'deferred/{fragment}F.glsl', indexed_lookup() if index >= 4 else ''),
                 stage(FRAGMENT, 'deferred/globalF.glsl')]
    candidate = (GENERATED / f'simple{index}_{count}.glsl').read_text(encoding='utf-8')
    return program(vertices + reference), program(vertices + [(FRAGMENT, candidate)])


def index_stream(vao):
    # Two distinct triangles per draw exercise flat interpolation, including
    # the magenta fallback on either side of the valid signed index range.
    values = np.repeat(np.array([0, 1, 2, 3, -1, 4], np.int32), 3)
    buffer = U()
    fn('glCreateBuffers', None, I, P)(1, C.byref(buffer))
    fn('glNamedBufferStorage', None, U, S, P, U)(buffer, values.nbytes, values.ctypes.data, 0)
    fn('glVertexArrayVertexBuffer', None, U, U, U, S, I)(vao, 1, buffer, 0, values.itemsize)
    return buffer


def setup(shader, vao, sources, index, skin, batch, case):
    use(shader)
    bind_geometry(shader, vao)
    set_matrices(shader, skin)
    if index >= 4:
        attr = fn('glGetAttribLocation', I, U, C.c_char_p)(shader, b'texture_index')
        assert attr >= 0
        fn('glVertexArrayAttribIFormat', None, U, U, I, U, U)(vao, attr, 1, 0x1404, batch * 6 * 4)
        fn('glVertexArrayAttribBinding', None, U, U, U)(vao, attr, 1)
        fn('glEnableVertexArrayAttrib', None, U, U)(vao, attr)
        names = ('tex0', 'tex1', 'tex2', 'tex3')
    else:
        names = ('diffuseMap', 'bumpMap') if index == 3 else ('diffuseMap',)
    for channel, name in enumerate(names):
        image = sources[channel]
        slot = 1 - channel if index == 3 and case >= 2 else channel
        fn('glUniform1i', None, I, I)(location(shader, name), slot)
        fn('glBindTextureUnit', None, U, U)(slot, image)
        param = fn('glTextureParameteri', None, U, U, I)
        param(image, 0x2800, LINEAR if case else NEAREST)
        param(image, 0x2801, TRILINEAR if case else NEAREST)

    scalar = fn('glUniform1f', None, I, F)
    if index != 2:
        scalar(location(shader, 'mirror_flag'), int(case >= 2))
        fn('glUniform4f', None, I, F, F, F, F)(location(shader, 'clipPlane'), .75, .81, .3, -.06)
    if index not in (0, 4):
        cutoff = (.75 if batch == 2 else .5, 0, 0, .24)[case]
        scalar(location(shader, 'minimum_alpha'), cutoff)


def compare():
    fn('glEnable', None, U)(0x0B71)  # Depth test
    fn('glDepthFunc', None, U)(0x0203)  # LEQUAL
    vao = geometry()
    stream = index_stream(vao)
    images = maps()
    sources = [images[name] for name in ('diffuseMap', 'bumpMap', 'specularMap', 'emissiveMap')]
    comparisons = writes = 0
    for index, (_, name) in enumerate(PASSES):
        for count in (3, 4):
            for skin in ((False, True) if index >= 3 else (False,)):
                pair = programs(index, count, skin)
                for hdr in (False, True):
                    buffers = target(SHAPE, count, hdr)
                    for batch in range(3 if index >= 4 else 1):
                        coverage = []
                        for case in range(4):
                            samples = []
                            for shader in pair:
                                setup(shader, vao, sources, index, skin, batch, case)
                                samples.append(capture(count))
                            tag = name, count, skin, hdr, batch, case
                            (z, colors), (z2, colors2) = samples
                            assert np.array_equal(z, z2), (tag, 'D24', np.count_nonzero(z != z2))
                            for slot, (a, b) in enumerate(zip(colors, colors2)):
                                assert np.array_equal(a, b), (tag, slot, np.count_nonzero(a != b))
                            if batch == 2:
                                # Magenta, modulated by a varying nonzero tint.
                                rgb = colors[0, z < 1, :3]
                                assert np.all(rgb[:, 1] == 0) and np.all(rgb[:, (0, 2)] > 0), tag
                            coverage.append(np.count_nonzero(z < 1))
                            writes += coverage[-1]
                            comparisons += 1
                        assert min(coverage) > 0, (tag, coverage)
                        if index not in (0, 4):
                            assert coverage[0] < coverage[1], (tag, 'mask', coverage)
                        if index != 2:
                            assert coverage[2] < coverage[1], (tag, 'mirror', coverage)
                        else:
                            assert coverage[2] == coverage[1], (tag, 'no mirror', coverage)
                    release(*buffers)
                if count == 4 and not skin and index in (3, 5):
                    benchmark(pair, lambda shader: setup(shader, vao, sources, index, skin, 0, 1), name)
                use(0)
                for shader in pair:
                    fn('glDeleteProgram', None, U)(shader)
    fn('glDeleteBuffers', None, I, P)(1, C.byref(stream))
    pixels = comparisons * SHAPE[0] * SHAPE[1]
    print(f'PASS {comparisons} exact MRT and D24 pairs, {pixels:,} pixels, {writes:,} depth writes')


if __name__ == '__main__':
    run(compare)
