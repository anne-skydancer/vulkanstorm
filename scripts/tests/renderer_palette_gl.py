# SPDX-License-Identifier: GPL-3.0-or-later
"""Windows WGL comparison of the two object skin helpers, including the actual PBR G-buffer."""
import ctypes as C
from pathlib import Path
import sys

import numpy as np

from test_renderer_palette import SKIN, adapted_shader

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'perf'))
from slang_gbuffer import (I, P, S, U, VERTEX, FRAGMENT, ROOT, GENERATED, SHAPE, fn, program,
                           use, location, run, geometry, maps, target, setup, capture, release)


def compare():
    original, alternate = SKIN.read_text(), adapted_shader()
    header = '#version 420\n#define HAS_SKIN 1\n#define MAX_JOINTS_PER_MESH_OBJECT 110\n'
    helper = header.replace('420', '460') + '#define LL_POSE_RING_V1 1\n' + alternate
    names = (U * 2)()
    fn('glCreateBuffers', None, I, P)(2, names)
    storage = fn('glNamedBufferStorage', None, U, S, P, U)
    storage(names[0], 6 << 20, None, 0xc2)
    mapped = fn('glMapNamedBufferRange', P, U, S, S, U)(names[0], 0, 6 << 20, 0xc2)
    assert mapped
    bind = fn('glBindBufferBase', None, U, U, U)
    matrix = fn('glUniformMatrix3x4fv', None, I, I, C.c_ubyte, P)
    select = fn('glProgramUniform1i', None, U, I, I)
    delete = fn('glDeleteProgram', None, U)
    count = 4096
    output = np.empty((count, 16), np.float32)
    storage(names[1], output.nbytes, None, 0)
    bind(0x90d2, 6, names[1])
    main = """#version 460
layout(std430,binding=6) writeonly buffer Transforms { mat4 result[]; };
mat4 getObjectSkinnedTransform();
void main() { result[gl_VertexID] = getObjectSkinnedTransform(); gl_Position = vec4(0,0,0,1); }
"""
    pair = [program([(VERTEX, main), (VERTEX, stage)]) for stage in (header + original, helper)]
    location_slot = location(pair[1], 'displayPose')
    vao, vbo = U(), U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glCreateBuffers', None, I, P)(1, C.byref(vbo))
    rng = np.random.default_rng(2475)
    weights = rng.integers(0, 110, (count, 4)).astype(np.float32)
    weights += rng.uniform(.03, .97, weights.shape).astype(np.float32)
    storage(vbo, weights.nbytes, weights.ctypes.data, 0)
    fn('glVertexArrayVertexBuffer', None, U, U, U, S, I)(vao, 0, vbo, 0, 16)
    fn('glBindVertexArray', None, U)(vao)
    fn('glEnable', None, U)(0x8c89)  # rasterizer discard

    def transforms(shader, pose, feedback=False):
        use(shader)
        loc = fn('glGetAttribLocation', I, U, C.c_char_p)(shader, b'weight4')
        assert loc >= 0
        fn('glVertexArrayAttribFormat', None, U, U, I, U, C.c_ubyte, U)(vao, loc, 4, 0x1406, 0, 0)
        fn('glVertexArrayAttribBinding', None, U, U, U)(vao, loc, 0)
        fn('glEnableVertexArrayAttrib', None, U, U)(vao, loc)
        matrix(location(shader, 'matrixPalette'), len(pose), 0, pose.ctypes.data)
        if feedback:
            position = fn('glGetAttribLocation', I, U, C.c_char_p)(shader, b'position')
            assert position >= 0
            fn('glDisableVertexArrayAttrib', None, U, U)(vao, position)
            fn('glVertexAttrib3f', None, U, C.c_float, C.c_float, C.c_float)(position, -.92, .85, .24)
            mv = np.array([.8,-.6,0,0, .6,.8,0,0, 0,0,1,0, -58.2,-79,-3576.24,1], np.float32)
            pr = np.array([.7,0,0,0, 0,1.3,0,0, 0,0,-1,-1, 0,0,-.2,0], np.float32)
            for name, value in (('modelview_matrix', mv), ('projection_matrix', pr)):
                fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)(location(shader, name), 1, 0, value.ctypes.data)
            fn('glBeginTransformFeedback', None, U)(0)
        fn('glDrawArrays', None, U, I, I)(0, 0, count)
        if feedback:
            fn('glEndTransformFeedback', None)()
        fn('glMemoryBarrier', None, U)(0x0200)
        fn('glGetNamedBufferSubData', None, U, S, S, P)(names[1], 0, output.nbytes, output.ctypes.data)
        assert not fn('glGetError', U)() and np.isfinite(output).all()
        return output.ravel()[:count * (7 if feedback else 16)].copy()

    capacity = (2 << 20) // 48
    for offset in (0, capacity + 9, 3 * capacity - 110):
        pose = rng.normal(size=(110, 12)).astype(np.float32)
        stale = np.zeros_like(pose)
        reference = transforms(pair[0], pose)
        C.memmove(mapped + 48 * offset, pose.ctypes.data, pose.nbytes)
        bind(0x90d2, 7, names[0])
        select(pair[1], location_slot, (offset << 8) | 110)
        assert np.array_equal(reference, transforms(pair[1], stale))
        select(pair[1], location_slot, 0)
        bind(0x90d2, 7, 0)
        assert not np.array_equal(reference, transforms(pair[1], stale))
        assert np.array_equal(reference, transforms(pair[1], pose))
    use(0)
    for shader in pair:
        delete(shader)
    print(f'PASS {3 * count:,} distinct 110-joint transforms, all three slices, fallback and stale controls')

    # Capture the actual final positions and view-space varyings without
    # changing the code of the five consuming vertex programs.
    bind(0x90d2, 6, 0)
    bind(0x8c8e, 0, names[1])
    pose[:, [3, 7, 11]] += [58.2, 79, 3576.24]
    C.memmove(mapped + 48 * offset, pose.ctypes.data, pose.nbytes)
    for path in ('alphaV', 'materialV', 'fullbrightV', 'pbropaqueV', 'pbralphaV'):
        prefix = header + '#define DIFFUSE_ALPHA_MODE 1\n#define USE_INDEXED_TEX 1\n#define USE_VERTEX_COLOR 1\n'
        stages = [(VERTEX, prefix + (ROOT / 'deferred' / f'{path}.glsl').read_text())]
        if path.startswith('pbr'):
            stages.append((VERTEX, header + (ROOT / 'deferred/textureUtilV.glsl').read_text()))
        if path in ('alphaV', 'fullbrightV'):
            stages.append((VERTEX, header + (ROOT / 'objects/indexedTextureV.glsl').read_text()))
        if path == 'fullbrightV':
            stages.append((VERTEX, header + 'void calcAtmospherics(vec3 v) {}'))
        pair = [program([*stages, (VERTEX, stage)]) for stage in (header + original, helper)]
        varyings = (C.c_char_p * 2)(b'gl_Position', b'vary_position')
        for shader in pair:
            fn('glTransformFeedbackVaryings', None, U, I, P, U)(shader, 2, varyings, 0x8c8c)
            fn('glLinkProgram', None, U)(shader)
            ok = I()
            fn('glGetProgramiv', None, U, U, P)(shader, 0x8b82, C.byref(ok))
            assert ok.value
        expected = transforms(pair[0], pose, True)
        bind(0x90d2, 7, names[0])
        select(pair[1], location(pair[1], 'displayPose'), (offset << 8) | 110)
        assert np.array_equal(expected, transforms(pair[1], stale, True)), (path, 'SSBO')
        select(pair[1], location(pair[1], 'displayPose'), 0)
        bind(0x90d2, 7, 0)
        assert np.array_equal(expected, transforms(pair[1], pose, True)), (path, 'fallback')
        use(0)
        for shader in pair:
            delete(shader)
    fn('glDisable', None, U)(0x8c89)
    print(f'PASS {5 * count:,} exact high-altitude clip and view positions across five vertex stages')

    fn('glEnable', None, U)(0x0b71)
    fn('glDepthFunc', None, U)(0x0203)
    vao, sources = geometry(), maps()
    pose = np.array([1,0,0,0, 0,1,0,0, 0,0,1,0,
                     .92,.36,0,-.12, -.36,.92,0,.11, 0,0,1,.33], dtype=np.float32)
    offset = 2 * capacity + 1
    C.memmove(mapped + 48 * offset, pose.ctypes.data, pose.nbytes)
    for mrt in (3, 4):
        prefix = header + ('#define HAS_EMISSIVE 1\n' if mrt == 4 else '')
        stages = [(VERTEX, prefix + (ROOT / 'deferred' / path).read_text())
                  for path in ('pbropaqueV.glsl', 'textureUtilV.glsl')]
        stages.append((FRAGMENT, (GENERATED / f'pbr{mrt}.glsl').read_text()))
        pair = [program([*stages, (VERTEX, stage)]) for stage in (header + original, helper)]
        for hdr in (False, True):
            buffers = target(SHAPE, mrt, hdr)
            for case in range(3):
                setup(pair[0], vao, sources, None, mrt, True, case)
                expected = capture(mrt)
                assert np.count_nonzero(expected[0] < 1)
                setup(pair[1], vao, sources, None, mrt, True, case)
                matrix(location(pair[1], 'matrixPalette'), 2, 0, stale.ctypes.data)
                bind(0x90d2, 7, names[0])
                select(pair[1], location(pair[1], 'displayPose'), (offset << 8) | 2)
                assert all(np.array_equal(a,b) for a,b in zip(expected, capture(mrt)))
            release(*buffers)
        use(0)
        for shader in pair:
            delete(shader)
    fn('glDeleteBuffers', None, I, P)(2, names)
    assert not fn('glGetError', U)()
    print(f'PASS {12 * SHAPE[0] * SHAPE[1]:,} PBR pixels, exact MRT and D24, 3/4 attachments, mask and mirror')


if __name__ == '__main__':
    run(compare)
