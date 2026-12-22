# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare separate Slang texture and skin objects on Windows OpenGL 4.6.

Run python -B scripts/tests/renderer_world_helpers_gl.py with NumPy and
clang++ or g++ on PATH. The existing PBR fixture supplies the full G-buffer
checks. Unchanged alpha and terrain consumers isolate the helper changes.
"""
import ctypes as C
from unittest.mock import patch

import numpy as np

import renderer_pbr_vertex_gl as p
from renderer_pbr_vertex_gl import I, P, S, U, VERTEX, fn, use


WORLD = p.ROOT / 'slang/world'
TEXTURE = (WORLD / 'textureUtilV.glsl').read_text(encoding='utf-8')
SKIN = (WORLD / 'objectSkinV.glsl').read_text(encoding='utf-8')
RING = (WORLD / 'objectSkinRingV.glsl').read_text(encoding='utf-8')
FIXED = p.ROOT / 'deferred'
BASE = '#version 420\n'
ORIGINAL = BASE + (FIXED / 'textureUtilV.glsl').read_text(encoding='utf-8')
UNIFORM = BASE + '#define MAX_JOINTS_PER_MESH_OBJECT 110\n' + p.palette.SKIN.read_text(encoding='utf-8')


def opaque():
    # Keep the original program and every existing comparison intact. Only
    # change the auxiliary objects linked into the generated candidate.
    original_link, original_program = p.link, p.program

    def paired(slang, helper, mrt, feedback=False):
        if not slang:
            return original_link(slang, helper, mrt, feedback)

        def candidate(stages):
            assert stages[1][0] == VERTEX and 'khr_texture_transform(' in stages[1][1]
            stages[1] = (VERTEX, TEXTURE)
            if helper:
                assert stages[2] == (VERTEX, helper)
                stages[2] = (VERTEX, RING if 'displayPose' in helper else SKIN)
            return original_program(stages)

        with patch.object(p, 'program', candidate):
            return original_link(slang, helper, mrt, feedback)

    with patch.object(p, 'link', paired):
        p.compare()


def link(vertex, texture, names, skin=None):
    stages = [(VERTEX, vertex), (VERTEX, texture)]
    if skin:
        stages.append((VERTEX, skin))
    shader = p.program(stages)
    for name, slot in p.ATTRIBS.items():
        fn('glBindAttribLocation', None, U, U, C.c_char_p)(shader, slot, name.encode())
    fields = (C.c_char_p * len(names))(*(name.encode() for name in names))
    fn('glTransformFeedbackVaryings', None, U, I, P, U)(shader, len(fields), fields, 0x8C8C)
    fn('glLinkProgram', None, U)(shader)
    ok = I()
    fn('glGetProgramiv', None, U, U, P)(shader, 0x8B82, C.byref(ok))
    if not ok.value:
        log = C.create_string_buffer(8192)
        fn('glGetProgramInfoLog', None, U, I, P, P)(shader, len(log), None, log)
        raise AssertionError(log.value.decode())
    if skin:
        for joint in (0, 109):
            p.location(shader, f'matrixPalette[{joint}]')
    return shader


def alpha():
    source = (FIXED / 'pbralphaV.glsl').read_text(encoding='utf-8')
    fields = {**p.OUTPUTS, 'vary_fragcoord': 3}
    old_ring = '#version 460\n#define MAX_JOINTS_PER_MESH_OBJECT 110\n' + p.palette.adapted_shader()
    for mode, reference, candidate in (('static', None, None), ('rigged', UNIFORM, SKIN),
                                       ('ring', old_ring, RING), ('fallback', UNIFORM, RING)):
        vertex = BASE + ('#define HAS_SKIN 1\n' if reference else '') + source
        pair = (link(vertex, ORIGINAL, fields, reference), link(vertex, TEXTURE, fields, candidate))
        with patch.dict(p.OUTPUTS, fields):
            for altitude in (0., 3576.24):
                # Fallback leaves the ring selector at zero after link.
                p.compare_vertices(pair, 'rigged' if mode == 'fallback' else mode, altitude)
        use(0)
        for shader in pair:
            fn('glDeleteProgram', None, U)(shader)
        print(f'PASS alpha {mode}, {2*p.N*len(p.CAMERAS):,} vertices x {sum(fields.values())} components')


def terrain(planes):
    vertex = (BASE + f'#define TERRAIN_PLANAR_TEXTURE_SAMPLE_COUNT {planes}\n' +
              (FIXED / 'pbrterrainV.glsl').read_text(encoding='utf-8'))
    names = ('vary_coords', 'vary_tangents', 'vary_signs')
    pair = [link(vertex, helper, names) for helper in (ORIGINAL, TEXTURE)]
    data, _ = p.inputs(False, 3576.24)
    values = np.empty((p.N, (8 if planes == 1 else 40) + 16), dtype='f')
    output, vbo = map(p.create_buffer, (values, data))
    vao = U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glVertexArrayVertexBuffer', None, U, U, U, S, I)(vao, 0, vbo, 0, data.strides[0])
    fn('glBindBufferBase', None, U, U, U)(p.FEEDBACK, 0, output)

    def read(shader, transforms):
        use(shader)
        p.bind_geometry(shader, vao)
        p.matrix(shader, 'normal_matrix', 3, np.eye(3))
        fn('glUniform4fv', None, I, I, P)(p.location(shader, 'terrain_texture_transforms'),
                                           5, transforms.ctypes.data)
        fn('glClearNamedBufferData', None, U, U, U, U, P)(
            output, 0x822E, 0x1903, 0x1406, C.byref(C.c_float(float('nan'))))
        fn('glBeginTransformFeedback', None, U)(0)
        fn('glDrawArrays', None, U, I, I)(0, 0, p.N)
        fn('glEndTransformFeedback', None)()
        fn('glGetNamedBufferSubData', None, U, S, S, P)(output, 0, values.nbytes, values.ctypes.data)
        assert not fn('glGetError', U)() and np.isfinite(values).all()
        return values.copy()

    mapping = np.array([[.25, .75, .1, -.23, .79], [-1., .11, -.45, .05, -.094],
                        [.43, -1.02, .92, .4, .9], [0., 0., 0., .35, -.1]], dtype='f')
    expected, actual = (read(shader, mapping) for shader in pair)
    assert np.array_equal(expected, actual), (planes, np.count_nonzero(expected != actual),
                                             np.abs(expected - actual).max())
    # A shifted KHR offset must move only the UVs, not the tangent bases.
    mapping[1, 3] += .5
    control = read(pair[1], mapping)
    assert np.any(control[:, :-16] != expected[:, :-16])
    assert np.array_equal(control[:, -16:], expected[:, -16:])
    use(0)
    for shader in pair:
        fn('glDeleteProgram', None, U)(shader)
    fn('glBindBufferBase', None, U, U, U)(p.FEEDBACK, 0, 0)
    fn('glDeleteBuffers', None, I, P)(2, (U * 2)(output, vbo))
    fn('glDeleteVertexArrays', None, I, P)(1, C.byref(vao))
    print(f'PASS terrain {planes} planes, {values.size:,} exact components, offset control')


def compare():
    opaque()
    fn('glEnable', None, U)(0x8C89)
    alpha()
    terrain(1)
    terrain(3)
    fn('glDisable', None, U)(0x8C89)
    assert not fn('glGetError', U)()


if __name__ == '__main__':
    p.run(compare)
