# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the shipped world PBR vertices with the fixed pbropaqueV.glsl.

Run python -B scripts/tests/renderer_pbr_vertex_gl.py on Windows GL 4.6
with NumPy and clang++ or g++ on PATH. Transform feedback samples every
vertex output. Separate uninstrumented links compare the actual G-buffer.
Both paths use the same material fragment. HUDs use a different contract.
"""
import ctypes as C
import os
from pathlib import Path
import sys

import numpy as np

import test_renderer_palette as palette

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'perf'))
from slang_gbuffer import (I, P, S, U, VERTEX, FRAGMENT, ROOT, GENERATED, SHAPE, fn,
                           program, use, bind_geometry, location, run, geometry, maps,
                           target, setup, capture, release)
from slang_world import CAMERAS, camera, precompose


# LLShaderMgr's reserved attribute slots. A link using the driver's own
# allocation can hide a misplaced explicit location in generated GLSL.
ATTRIBS = {'position': 0, 'normal': 1, 'texcoord0': 2, 'diffuse_color': 6,
           'tangent': 8, 'weight4': 10}
MAPS = ('base_color', 'normal', 'metallic_roughness', 'emissive')
OUTPUTS = {'gl_Position': 4, 'vary_position': 3, 'vary_normal': 3, 'vary_tangent': 3,
           'vary_sign': 1, 'vertex_color': 4, **{name + '_texcoord': 2 for name in MAPS}}
N, JOINTS, OFFSET = 2048, 110, 97
SSBO, FEEDBACK = 0x90D2, 0x8C8E


def link(slang, helper, mrt, feedback=False):
    header = '#version 420\n' + ('#define HAS_SKIN 1\n' if helper else '')
    if slang:
        filename = 'pbrRigged.glsl' if helper else 'pbrStatic.glsl'
        vertex = (ROOT / 'slang/world' / filename).read_text(encoding='utf-8')
    else:
        vertex = header + (ROOT / 'deferred/pbropaqueV.glsl').read_text(encoding='utf-8')
    texture = ((ROOT / 'slang/world/textureUtilV.glsl').read_text(encoding='utf-8') if slang else
               header + (ROOT / 'deferred/textureUtilV.glsl').read_text(encoding='utf-8'))
    stages = [(VERTEX, vertex), (VERTEX, texture)]
    if helper:
        stages.append((VERTEX, helper))
    stages.append((FRAGMENT, (GENERATED / f'pbr{mrt}.glsl').read_text(encoding='utf-8')))
    shader = program(stages)
    for name, slot in ATTRIBS.items():
        fn('glBindAttribLocation', None, U, U, C.c_char_p)(shader, slot, name.encode())
    if feedback:
        names = (C.c_char_p * len(OUTPUTS))(*(name.encode() for name in OUTPUTS))
        fn('glTransformFeedbackVaryings', None, U, I, P, U)(shader, len(names), names, 0x8C8C)
    fn('glLinkProgram', None, U)(shader)
    ok = I()
    fn('glGetProgramiv', None, U, U, P)(shader, 0x8B82, C.byref(ok))
    if not ok.value:
        log = C.create_string_buffer(8192)
        fn('glGetProgramInfoLog', None, U, I, P, P)(shader, len(log), None, log)
        raise AssertionError(log.value.decode())
    for name, slot in ATTRIBS.items():
        expected = -1 if name == 'weight4' and not helper else slot
        assert fn('glGetAttribLocation', I, U, C.c_char_p)(shader, name.encode()) == expected, name
    return shader


def create_buffer(values):
    name = U()
    fn('glCreateBuffers', None, I, P)(1, C.byref(name))
    fn('glNamedBufferStorage', None, U, S, P, U)(name, values.nbytes, values.ctypes.data, 0)
    return name.value


def inputs(skin, altitude):
    rng = np.random.default_rng(72638)
    # Same interleaved layout as slang_gbuffer.geometry. The static sheet
    # spans 30.5 x 49 m. A rigged mesh receives altitude through its pose.
    data = rng.uniform(-1, 1, (N, 24)).astype('f')
    if not skin:
        data[:, :3] *= (15.25, 24.5, .005)
        data[:, 2] += altitude
    data[:, 3:7] = rng.integers(0, 256, (N, 4)) / 255
    data[:, 9] = .83
    data[:, 10] = 1
    data[:, 11:13] *= .14
    data[:, 13] = np.where(np.arange(N) % 2, -1, 1)
    data[:, 14:16] *= 3
    data[:, 20:] = rng.integers(0, JOINTS, (N, 4)) + rng.uniform(.03, .97, (N, 4))
    # Single joint, repeated joint, clamp both index ends, unnormalised mix.
    data[:4, 20:] = ((109.5, 0, 0, 0), (2.25, 2.75, 0, 0),
                      (-1.25, 128.25, 0, 0), (.7, 37.2, 63.1, 109.9))
    pose = np.zeros((OFFSET + JOINTS, 3, 4), 'f')
    joints = pose[OFFSET:]
    joints[:, :, :3] = np.eye(3) + rng.uniform(-.25, .25, (JOINTS, 3, 3))
    joints[:, :, 3] = rng.uniform(-2, 2, (JOINTS, 3))
    joints[:, 2, 3] += altitude
    return data, pose


def matrix(shader, name, size, data, count=1):
    data = np.ascontiguousarray(data, dtype='f')
    fn(f'glUniformMatrix{size}fv', None, I, I, C.c_ubyte, P)(
        location(shader, name), count, 0, data.ctypes.data)


def compare_vertices(pair, mode, altitude):
    skin = mode != 'static'
    data, pose = inputs(skin, altitude)
    values = np.full((N, sum(OUTPUTS.values())), np.nan, 'f')
    vbo, palettes, output = map(create_buffer, (data, pose, values))
    vao = U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glVertexArrayVertexBuffer', None, U, U, U, S, I)(vao, 0, vbo, 0, data.strides[0])
    bind = fn('glBindBufferBase', None, U, U, U)
    bind(FEEDBACK, 0, output)
    bind(SSBO, 7, palettes)
    stale = np.zeros_like(pose[OFFSET:])

    def read(shader, view, projection, case):
        use(shader)
        bind_geometry(shader, vao)
        matrix(shader, 'modelview_matrix', 4, view)
        matrix(shader, 'projection_matrix', 4, projection)
        if skin:
            # Compare the ring fetch against the fixed uniform path. A stale
            # uniform palette and the empty SSBO prefix expose offset mistakes.
            ring = mode == 'ring' and shader == pair[1]
            matrix(shader, 'matrixPalette', '3x4', stale if ring else pose[OFFSET:], JOINTS)
            if mode == 'ring':
                fn('glUniform1i', None, I, I)(location(shader, 'displayPose'),
                                               (OFFSET << 8) | JOINTS if ring else 0)
        else:
            normal = np.linalg.inv(np.asarray(view).reshape(4, 4)[:3, :3]).T
            matrix(shader, 'normal_matrix', 3, normal)
        animation = np.eye(4, dtype='f')
        if case % 2:
            animation[[0, 1, 3], :2] = ((.82, .31), (-.16, 1.3), (.28, -.43))
        matrix(shader, 'texture_matrix0', 4, animation)
        for i, name in enumerate(MAPS):
            x = (1 + .35 * i) * (-1 if case & 1 else 1)
            y = (.9 + .04 * i) * (-1 if case & 2 else 1)
            if case == 4 and name == 'normal':
                x = y = 0  # default tangent weights
            uv = np.array([x, y, .19 * i - .05 * case, 0, .13 * i, -.24, 0, 0], 'f')
            fn('glUniform4fv', None, I, I, P)(location(shader, f'texture_{name}_transform'), 2,
                                               uv.ctypes.data)
        # A partial or missing draw must not reuse the preceding reference.
        fn('glClearNamedBufferData', None, U, U, U, U, P)(
            output, 0x822E, 0x1903, 0x1406, C.byref(C.c_float(float('nan'))))
        fn('glBeginTransformFeedback', None, U)(0)
        fn('glDrawArrays', None, U, I, I)(0, 0, N)
        fn('glEndTransformFeedback', None)()
        fn('glGetNamedBufferSubData', None, U, S, S, P)(output, 0, values.nbytes, values.ctypes.data)
        assert not fn('glGetError', U)() and np.isfinite(values).all()
        return values.copy()

    sensitive = 0
    for i, angles in enumerate(CAMERAS):
        projection, model_view = camera(altitude, *angles)
        view = model_view(.5, -.8)
        if not skin and i % 2:
            # A pure rotation can hide accidental use of the model-view
            # matrix in place of its inverse-transpose normal matrix.
            for axis in range(3):
                view[axis] *= .73
                view[axis + 4] *= 1.15
        expected, actual = (read(shader, view, projection, i) for shader in pair)
        start = 0
        for name, size in OUTPUTS.items():
            end = start + size
            a, b = expected[:, start:end], actual[:, start:end]
            if not np.array_equal(a, b):
                delta = np.abs(a - b)
                peak = np.unravel_index(delta.argmax(), delta.shape)
                raise AssertionError((mode, altitude, angles, name, 'unequal', np.count_nonzero(delta),
                                      'peak', delta[peak], peak, a[peak], b[peak]))
            start = end
        if not skin and altitude:
            # Deliberately reproduce the old single-precision cancellation
            # fault via uniforms, without rewriting either vertex program.
            wrong = read(pair[0], np.eye(4), precompose(projection, view), i)
            sensitive += np.count_nonzero(wrong[:, 2] != expected[:, 2])
    if not skin and altitude:
        assert sensitive
        print(f'PASS precomposed projection control changed {sensitive:,} clip Z values')
    bind(FEEDBACK, 0, 0)
    bind(SSBO, 7, 0)
    fn('glDeleteBuffers', None, I, P)(3, (U * 3)(vbo, palettes, output))
    fn('glDeleteVertexArrays', None, I, P)(1, C.byref(vao))


def select_ring(shader):
    # Use the same two-joint pose the shared G-buffer fixture just uploaded,
    # with a nonzero offset. Poison the fallback after copying its bytes.
    pose = np.zeros((OFFSET + 2, 3, 4), 'f')
    for i in range(2):
        joint = location(shader, f'matrixPalette[{i}]')
        fn('glGetUniformfv', None, U, I, P)(shader, joint, pose[OFFSET + i].ctypes.data)
    name = create_buffer(pose)
    fn('glBindBufferBase', None, U, U, U)(SSBO, 7, name)
    fn('glUniform1i', None, I, I)(location(shader, 'displayPose'), (OFFSET << 8) | 2)
    matrix(shader, 'matrixPalette', '3x4', pose[:2], 2)
    return U(name)


def compare():
    if Path(os.environ.get('TEMP', '')).name == '.fixture-tmp':
        palette.TEMP = Path(os.environ['TEMP'])
    defs = '#define HAS_SKIN 1\n#define MAX_JOINTS_PER_MESH_OBJECT 110\n'
    skin = '#version 420\n' + defs + palette.SKIN.read_text(encoding='utf-8')
    ring = '#version 460\n#define LL_POSE_RING_V1 1\n' + defs + palette.adapted_shader()
    vao, sources = geometry(), maps()
    fn('glEnable', None, U)(0x0B71)
    fn('glDepthFunc', None, U)(0x0203)
    for mode, helper in (('static', None), ('rigged', skin), ('ring', ring)):
        pair = [link(slang, helper, 4, True) for slang in (False, True)]
        fn('glEnable', None, U)(0x8C89)  # rasterizer discard
        for altitude in (0., 3576.24):
            compare_vertices(pair, mode, altitude)
        fn('glDisable', None, U)(0x8C89)
        use(0)
        for shader in pair:
            fn('glDeleteProgram', None, U)(shader)
        print(f'PASS {mode}: {2 * N * len(CAMERAS):,} vertices, {sum(OUTPUTS.values())} exact components')
        for mrt in (3, 4):
            pair = [link(slang, helper, mrt) for slang in (False, True)]
            for hdr in (False, True):
                buffers = target(SHAPE, mrt, hdr)
                for case in range(3):
                    results = []
                    for shader in pair:
                        setup(shader, vao, sources, None, mrt, bool(helper), case)
                        ring_buffer = select_ring(shader) if mode == 'ring' and shader == pair[1] else None
                        results.append(capture(mrt))
                        if ring_buffer:
                            fn('glDeleteBuffers', None, I, P)(1, C.byref(ring_buffer))
                    assert np.count_nonzero(results[0][0] < 1)
                    for label, a, b in zip(('D24', 'colour'), *results):
                        assert np.array_equal(a, b), (mode, mrt, hdr, case, label,
                                                      np.count_nonzero(a != b), np.abs(a - b).max())
                release(*buffers)
            use(0)
            for shader in pair:
                fn('glDeleteProgram', None, U)(shader)
        print(f'PASS {mode}: {12 * SHAPE[0] * SHAPE[1]:,} pixels, exact D24 and 3/4-MRT, mask and mirror')
    assert not fn('glGetError', U)()


if __name__ == '__main__':
    run(compare)
