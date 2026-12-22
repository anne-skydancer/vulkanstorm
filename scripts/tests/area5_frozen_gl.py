# SPDX-License-Identifier: GPL-3.0-or-later
"""Optional local replay of the pinned November mesh corpus, without exporting assets.

Use area5_frozen_gl.py --sample PATH/TO/sample.bin. The positions, packed weights,
triangle order and indices are real. Placements, pose and distant directional view
are fixed test inputs. This cannot measure visibility or a live viewer's FPS.
"""
import argparse
import ctypes as C
from hashlib import sha256
import json
from pathlib import Path
import struct
import sys
from time import perf_counter_ns

import numpy as np

# The shared GL harness consumes --opengl at import time.
if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sample', type=Path, required=True)
    parser.add_argument('--timings', type=int, default=0, help='number of timed iterations on native GL')
    args, sys.argv[1:] = parser.parse_known_args()

import area5_gpu_parity_gl as gl
from area5_gpu_parity_gl import I, U, P, S, VERTEX, fn, p

SAMPLE = 'f38506d4168bd3e2f081b9df9d799e24c075804dceea342b1687f8649c186719'
HEIGHT = 3576.24
RES = 1024
TRI = 0x0004
U16 = 0x1403
DISCARD = 0x8C89
INDIRECT = 0x8F3F


def read_sample(path):
    raw = path.read_bytes()
    if sha256(raw).hexdigest() != SAMPLE:
        raise ValueError('Expected the original 2,000-face November sample')
    seed, count, *_ = struct.unpack_from('<13I', raw)
    assert (seed, count) == (20261120, 2000)
    offset = 52
    groups = {}
    lanes = 0
    repairs = 0
    for _ in range(count):
        _, _, _, skinned, nv, ni = struct.unpack_from('<6I', raw, offset)
        width = 16 if skinned else 12
        v = np.frombuffer(raw, '<f4', nv * width, offset + 24).reshape(nv, width)
        offset += 24 + v.nbytes
        idx = np.frombuffer(raw, '<u2', ni, offset)
        offset += idx.nbytes
        assert ni % 3 == 0 and idx.max() < nv and np.isfinite(v[:, :6]).all()
        w = v[:, 12:].copy()
        if skinned:
            remap = w >= 110
            lanes += int(remap.sum())
            w[remap] = 109 + (w[remap] - np.floor(w[remap]))
        shape = np.zeros((nv, 12), dtype='f4')
        shape[:, :3] = v[:, 3:6]
        shape[:, 4:10] = v[:, 6:12]
        bad = ~np.isfinite(shape[:, 4:7]).all(axis=1)
        if bad.any():
            repairs += 1
            n = shape[bad, :3]
            t = np.cross(np.eye(3, dtype='f4')[np.argmin(np.abs(n), axis=1)], n)
            shape[bad, 4:7] = t / np.linalg.norm(t, axis=1, keepdims=True)
        assert np.isfinite(shape).all()
        groups.setdefault((bool(skinned), nv < 256), []).append((v[:, :3], shape, w, idx))
    assert offset == len(raw) and lanes == 692 and repairs == 29
    return groups


def reference_vao(pos, weights, elements, shading):
    name = U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(name))
    for loc, buf, size in [(p.ATTRIBS['position'], pos, 3), (p.ATTRIBS['weight4'], weights, 4)]:
        if buf:
            fn('glVertexArrayVertexBuffer', None, U, U, U, S, I)(name, loc, buf, 0, 16)
            fn('glEnableVertexArrayAttrib', None, U, U)(name, loc)
            fn('glVertexArrayAttribFormat', None, U, U, I, U, C.c_ubyte, U)(name, loc, size, 0x1406, 0, 0)
            fn('glVertexArrayAttribBinding', None, U, U, U)(name, loc, loc)
    if weights:
        loc = p.ATTRIBS['normal']
        fn('glVertexArrayVertexBuffer', None, U, U, U, S, I)(name, loc, shading, 0, 48)
        fn('glEnableVertexArrayAttrib', None, U, U)(name, loc)
        fn('glVertexArrayAttribFormat', None, U, U, I, U, C.c_ubyte, U)(name, loc, 3, 0x1406, 0, 0)
        fn('glVertexArrayAttribBinding', None, U, U, U)(name, loc, loc)
    fn('glVertexArrayElementBuffer', None, U, U)(name, elements)
    return name.value


def programs(skin, pulled, world):
    flags = (('HAS_SKIN',) if skin else ()) + (('MESH_PULL',) if pulled else ())
    if world:
        ref = [(VERTEX, (gl.WORLD_DIR / ('pbrRigged.glsl' if skin else 'pbrStatic.glsl')).read_text()),
               (VERTEX, (gl.WORLD_DIR / 'textureUtilV.glsl').read_text())]
    else:
        ref = [(VERTEX, (gl.GEOM_DIR / ('shadowSkinnedV.glsl' if skin else 'shadowV.glsl')).read_text())]
    if skin:
        ref.append((VERTEX, (gl.WORLD_DIR / 'objectSkinRingV.glsl').read_text()))
    src = gl.mesh_stage_sources('meshPbrV' if world else 'meshSunShadowV', flags)
    fields = ['gl_Position', 'vary_normal'] if world and skin else ['gl_Position']
    return (gl.link_program(ref, legacy_attribs=True, tf_varyings=fields),
            gl.link_program(src, tf_varyings=fields))


class Group:
    """One compatible run. Both paths use the same local U16 triangle lists."""
    def __init__(self, faces, skin, pulled, view, proj):
        self.skin = skin
        self.pulled = pulled
        self.commands = []
        self.loops = []
        positions, baked, shading, weights, indices = [], [], [], [], []
        orders, placements = [bytes(32)] * 5, []
        first, vertex = 0, 0
        for row, (xyz, shape, wt, idx) in enumerate(faces):
            model, place = gl.make_placement_bytes(HEIGHT, (row % 40 - 19.5)*1.3,
                                                   (row // 40 - 12)*1.3, row * 11 % 360)
            placements.append(place)
            positions.append(xyz)
            shading.append(shape)
            if skin:
                weights.append(wt)
            else:
                baked.append(gl.sse_affine_bake(model, xyz))
            indices.append(idx)
            orders.append(gl.make_order_bytes(row, 0, vertex, region_slot=0 if skin else 1))
            self.commands.append((len(idx), 1, first, 0 if pulled else vertex, row + 5))
            self.loops.append((TRI, len(idx), U16, first*2, vertex))
            first += len(idx)
            vertex += len(xyz)
        self.n = first
        self.v = vertex
        self.pos = p.create_buffer(np.pad(np.vstack(positions), ((0, 0), (0, 1))))
        self.sh = p.create_buffer(np.vstack(shading))
        self.wt = p.create_buffer(np.vstack(weights)) if skin else 0
        elems = p.create_buffer(np.concatenate(indices))
        self.placement = p.create_buffer(np.frombuffer(b''.join(placements), 'u1'))
        self.indirect = p.create_buffer(np.array(self.commands, dtype='u4'))
        ob = p.create_buffer(np.frombuffer(b''.join(orders), 'u1'))
        self.vao = gl.create_mesh_vao(self.pos, self.sh, self.wt, ob, elems, pulled, skin)
        pos = self.pos if skin else p.create_buffer(np.pad(np.vstack(baked), ((0, 0), (0, 1))))
        self.ref = reference_vao(pos, self.wt, elems, self.sh)
        self.programs = {}
        for world in (False, True):
            old, new = programs(skin, pulled, world)
            self.programs[world] = old, new
            gl.use(old)
            if world or skin:
                p.matrix(old, 'modelview_matrix', 4, view)
                p.matrix(old, 'projection_matrix', 4, proj)
            else:
                p.matrix(old, 'modelview_projection_matrix', 4, (view.reshape(4,4) @ proj.reshape(4,4)).ravel())
            if skin:
                for prog in (old, new):
                    gl.use(prog)
                    loc = fn('glGetUniformLocation', I, U, C.c_char_p)(prog, b'displayPose')
                    assert loc >= 0
                    fn('glUniform1i', None, I, I)(loc, (p.OFFSET << 8) | 110)
        self.single = fn('glDrawElementsBaseVertex', None, U, I, U, P, I)
        self.multi = fn('glMultiDrawElementsIndirect', None, U, U, P, I, I)
        gl.checked('allocate frozen geometry')

    def bind(self, store, world=False):
        gl.use(self.programs[world][store])
        fn('glBindVertexArray', None, U)(self.vao if store else self.ref)
        if store:
            bind = fn('glBindBufferBase', None, U, U, U)
            bind(p.SSBO, 0, self.placement)
            if self.pulled:
                bind(p.SSBO, 3, self.pos)
                bind(p.SSBO, 4, self.sh)
                bind(p.SSBO, 5, self.wt)
            fn('glBindBuffer', None, U, U)(INDIRECT, self.indirect)

    def issue(self, store):
        if store:
            self.multi(TRI, U16, None, len(self.commands), 20)
        else:
            for args in self.loops:
                self.single(*args)

    def clip(self, store, world):
        self.bind(store, world)
        # Separate, poisoned destinations so an incomplete write cannot pass.
        out = np.full((self.n, 7 if self.skin and world else 4), 0x7FC00001 + int(store), dtype='u4')
        target = p.create_buffer(out)
        bind = fn('glBindBufferBase', None, U, U, U)
        bind(p.FEEDBACK, 0, target)
        fn('glEnable', None, U)(DISCARD)
        fn('glBeginTransformFeedback', None, U)(TRI)
        self.issue(store)
        fn('glEndTransformFeedback', None)()
        fn('glDisable', None, U)(DISCARD)
        fn('glGetNamedBufferSubData', None, U, S, S, P)(target, 0, out.nbytes, out.ctypes.data)
        bind(p.FEEDBACK, 0, 0)
        fn('glDeleteBuffers', None, I, P)(1, C.byref(U(target)))
        gl.checked('indexed clip replay')
        assert np.isfinite(out.view('f4')).all()
        return out


def replay(path, repeats):
    data = read_sample(path)
    renderer = gl.get_string(0x1F01).decode()
    print(renderer, flush=True)
    view, _ = gl.camera_matrices(HEIGHT, 128., 37., (0., 0., 0.))
    proj = np.array([[1/32, 0, 0, 0], [0, 1/32, 0, 0], [0, 0, -1/128, 0],
                     [0, 0, -1, 1]], dtype='f4').ravel()
    view_bytes, _, _ = gl.make_view_block_bytes(view, proj, (0., 0., 0.))
    bind = fn('glBindBufferBase', None, U, U, U)
    bind(0x8A11, 8, p.create_buffer(np.frombuffer(view_bytes, 'u1')))
    bind(p.SSBO, 1, p.create_buffer(np.frombuffer(gl.make_look_bytes(), 'u1')))
    palette = np.zeros((p.OFFSET + 110, 3, 4), dtype='f4')
    pose = palette[p.OFFSET:]
    pose[:, :, :3] = np.eye(3, dtype='f4')
    pose[:, 2, 3] = HEIGHT
    pose[:, 0, 3] = np.linspace(-.75, .75, 110)
    pose[:, 1, 0] = np.linspace(.075, -.075, 110)
    bind(p.SSBO, 7, p.create_buffer(palette))
    fbo, depth, _ = gl.create_fbo(RES, RES)
    fn('glBindFramebuffer', None, U, U)(0x8D40, fbo)
    fn('glViewport', None, I, I, I, I)(0, 0, RES, RES)
    fn('glEnable', None, U)(0x0B71)
    fn('glDepthFunc', None, U)(0x0203)
    runs = []
    for (skin, pull), faces in sorted(data.items()):
        group = Group(faces, skin, pull, view, proj)
        print(f'skin={skin} pull={pull} faces={len(faces)} vertices={group.v} indices={group.n}', flush=True)
        for world in (False, True):
            old = group.clip(False, world)
            new = group.clip(True, world)
            if skin and world:
                assert np.array_equal(old[:, 4:], new[:, 4:]), ('rigged normal mismatch', pull,
                    np.count_nonzero(np.any(old[:, 4:] != new[:, 4:], axis=1)))
            differences = np.count_nonzero(np.any(old[:, :4] != new[:, :4], axis=1))
            assert not differences, (skin, pull, world, differences, group.n)
            del old, new
        runs.append(group)
    assert len(runs) == 4

    def draw(store, discard):
        fn('glClear', None, U)(0x100)
        if discard:
            fn('glEnable', None, U)(DISCARD)
        for run in runs:
            run.bind(store)
            run.issue(store)
        if discard:
            fn('glDisable', None, U)(DISCARD)

    def pixels(store):
        draw(store, False)
        result = gl.read_tex_u32(depth, RES, RES, True)
        gl.checked('frozen directional D24')
        assert (result < 0xffffffff).any()
        return result

    ref = pixels(False)
    assert np.array_equal(ref, pixels(True))
    stats = dict(renderer=renderer, faces=sum(len(r.commands) for r in runs),
                 sun_and_world_clip_vectors=sum(r.n for r in runs)*2,
                 rigged_normal_vectors=sum(r.n for r in runs if r.skin), normal_differences=0,
                 depth_pixels=ref.size, covered_pixels=int((ref < 0xffffffff).sum()),
                 clip_differences=0, depth_differences=0)
    if repeats:
        # Keep identical geometry and clip work in all four arms. The discard
        # delta includes primitive and raster work after vertex processing.
        # Time entire submissions, excluding timer retrieval and readback.
        # CPU times here include the Python binding, not viewer CPU time.
        timer = U()
        fn('glGenQueries', None, I, P)(1, C.byref(timer))
        modes = [(False, False), (True, False), (True, True), (False, True)]
        measurements = {arm: [] for arm in modes}
        for cycle in range(repeats + 2):
            for arm in modes:
                fn('glBeginQuery', None, U, U)(0x88BF, timer)
                start = perf_counter_ns()
                draw(*arm)
                elapsed = perf_counter_ns() - start
                fn('glEndQuery', None, U)(0x88BF)
                ns = C.c_uint64()
                fn('glGetQueryObjectui64v', None, U, U, P)(timer, 0x8866, C.byref(ns))
                gl.checked('elapsed time')
                if cycle >= 2:
                    measurements[arm].append((ns.value / 1e6, elapsed / 1e6))
            modes.append(modes.pop(0))
        fn('glDeleteQueries', None, I, P)(1, C.byref(timer))
        for (store, discard), timings in measurements.items():
            label = ('mdi' if store else 'direct') + ('_discard' if discard else '_depth')
            stats[label] = dict(zip(('gpu_ms', 'python_submit_ms'), np.median(timings, axis=0)))
    print(json.dumps(stats), flush=True)


if __name__ == '__main__':
    p.run(lambda: replay(args.sample, args.timings))
