# SPDX-License-Identifier: GPL-3.0-or-later
"""GL 4.6 pixel motion bound reductions. Native raster and consume, no viewer."""
import argparse
import ctypes as C
import hashlib
import itertools
import json
from pathlib import Path
import runpy
import sys
import tempfile
from unittest.mock import patch

import numpy as np

from transmission_test import build

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
SOURCE = HERE.parent/'shaders/motion_atomic.slang'
I, U, P, F, B, S = C.c_int, C.c_uint, C.c_void_p, C.c_float, C.c_ubyte, C.c_ssize_t
FB, TEX, ARRAY, COLOR, DEPTH, REDUI = 0x8D40, 0x0DE1, 0x8C1A, 0x8CE0, 0x8D00, 0x8D94
MODES = dict(blend=0, minimum=4, pairBounds=2, agree=1)
SCREEN = '''#version 460
void main() { gl_Position=vec4(gl_VertexID==1 ? 3.:-1.,gl_VertexID==2 ? 3.:-1.,0.,1.); }'''


def require(value, message):
    if not value:
        raise AssertionError(message)


def shaders():
    tmp = ROOT/'.fixture-tmp/m01'
    tmp.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=tmp) as path:
        work = Path(path)
        vs = build(work, SOURCE, 'planeVertex', [0], 'vert', first_zero=True)
        stages = {}
        for mode, read in zip([*MODES, 'late'],
                              ('readBlend', 'readMinimum', 'readPair', 'readAgree', 'readMinimum')):
            fs = build(work, SOURCE, mode, [] if mode == 'blend' else [1], 'frag')
            require(('early_fragment_tests' in fs) == (mode != 'late'), 'depth contract')
            consumer = build(work, SOURCE, read, [3 if mode == 'blend' else 2], 'frag')
            stages[mode] = (vs, fs, consumer)
        mask = build(work, SOURCE, 'maskAfterWrite', [1], 'frag')
        require('gl_SampleMask' in mask and 'early_fragment_tests' in mask, 'coverage control')
        stages['maskAfterWrite'] = (vs, mask, stages['minimum'][2])
        stages['depth'] = (SCREEN, build(work, SOURCE, 'seedDepth', [], 'frag'), stages['minimum'][2])
    return stages


class Bench:
    def __init__(self):
        source = shaders()
        with patch.object(sys, 'argv', [str(HERE/'motion_atomic.py')]):
            gl = runpy.run_path(str(ROOT/'scripts/perf/gl_test_context.py'))
        self.gl = gl['get_string'](0x1F02).decode()
        self.card = gl['get_string'](0x1F01).decode()
        self.link = gl['program']
        self.programs = {mode: (gl['program']([(0x8B31, v), (0x8B30, f)]),
                                gl['program']([(0x8B31, SCREEN), (0x8B30, r)]))
                         for mode, (v, f, r) in source.items()}
        for name, args in dict(CreateTextures=(U,I,P), TextureStorage2D=(U,I,U,I,I),
            TextureStorage2DMultisample=(U,I,U,I,I,B),
            TextureStorage3D=(U,I,U,I,I,I), TextureParameteri=(U,U,I), CreateFramebuffers=(I,P),
            NamedFramebufferTexture=(U,U,U,I), NamedFramebufferDrawBuffer=(U,U),
            NamedFramebufferReadBuffer=(U,U), ClearNamedFramebufferfv=(U,U,I,P),
            BindFramebuffer=(U,U), ClearTexImage=(U,I,U,U,P), BindImageTexture=(U,U,I,B,I,U,U),
            BindTextureUnit=(U,U), MemoryBarrier=(U,), CreateBuffers=(I,P),
            NamedBufferStorage=(U,S,P,U), NamedBufferSubData=(U,S,S,P), BindBufferBase=(U,U,U),
            CreateVertexArrays=(I,P), BindVertexArray=(U,), Viewport=(I,I,I,I), DepthMask=(B,),
            DepthFunc=(U,), Enable=(U,), Disable=(U,), BlendEquation=(U,), UseProgram=(U,),
            DrawArrays=(U,I,I), GetTextureImage=(U,I,U,U,I,P), GenQueries=(I,P), BeginQuery=(U,U),
            EndQuery=(U,), GetQueryObjectui64v=(U,U,P), DeleteQueries=(I,P)).items():
            setattr(self, name, gl['fn']('gl'+name, None, *args))
        self.status = gl['fn']('glCheckNamedFramebufferStatus', U, U, U)
        self.error = gl['fn']('glGetError', U)
        vao = U()
        self.CreateVertexArrays(1, C.byref(vao))
        self.BindVertexArray(vao)
        self.buffer = U()
        self.CreateBuffers(1, C.byref(self.buffer))
        self.NamedBufferStorage(self.buffer, 16*128, None, 0x100)
        self.BindBufferBase(0x90D2, 0, self.buffer)
        self.DepthFunc(0x0201)  # LESS
        self.BlendEquation(0x8007)  # MIN
        self.empty = (F*4)(*[65504]*4)
        self.empty_word = U(0xffffffff)

    def size(self, w, h):
        self.w, self.h = w, h
        self.Viewport(0, 0, w, h)

        def image(fmt, layers=0):
            obj = U()
            self.CreateTextures(ARRAY if layers else TEX, 1, C.byref(obj))
            if layers:
                self.TextureStorage3D(obj, 1, fmt, w, h, layers)
            else:
                self.TextureStorage2D(obj, 1, fmt, w, h)
            self.TextureParameteri(obj, 0x2801, 0x2600)
            self.TextureParameteri(obj, 0x2800, 0x2600)
            return obj

        def fbo(colour=None, depth=None):
            f = U()
            self.CreateFramebuffers(1, C.byref(f))
            if colour:
                self.NamedFramebufferTexture(f, COLOR, colour, 0)
            else:
                self.NamedFramebufferDrawBuffer(f, 0)
                self.NamedFramebufferReadBuffer(f, 0)
            if depth:
                self.NamedFramebufferTexture(f, DEPTH, depth, 0)
            require(self.status(f, FB) == 0x8CD5, 'incomplete framebuffer')
            return f

        self.targets = {m: image(0x8236, n) if n else image(0x881A) for m, n in MODES.items()}
        self.targets['late'] = self.targets['minimum']
        self.targets['maskAfterWrite'] = self.targets['minimum']
        depth = image(0x81A6)
        self.blend = fbo(self.targets['blend'], depth)
        self.atomic = fbo(None, depth)
        self.out = image(0x8814)
        self.output = fbo(self.out)
        self.DepthMask(1)
        self.ClearNamedFramebufferfv(self.atomic, 0x1801, 0, C.byref(F(.75)))
        self.DepthMask(0)
        require(not self.error(), 'allocation')

    def samples(self):
        depth, target = U(), U()
        self.CreateTextures(0x9100, 1, C.byref(depth))
        self.TextureStorage2DMultisample(depth, 8, 0x81A6, self.w, self.h, 1)
        self.CreateFramebuffers(1, C.byref(target))
        self.NamedFramebufferTexture(target, DEPTH, depth, 0)
        self.NamedFramebufferDrawBuffer(target, 0)
        self.NamedFramebufferReadBuffer(target, 0)
        require(self.status(target, FB) == 0x8CD5, '8x depth')
        self.BindFramebuffer(FB, target)
        self.Enable(0x809D)  # MULTISAMPLE
        self.Enable(0x0B71)
        self.DepthMask(1)
        self.DepthFunc(0x0207)
        self.UseProgram(self.programs['depth'][0])
        self.DrawArrays(4, 0, 3)
        self.DepthMask(0)
        self.DepthFunc(0x0201)
        previous, self.atomic = self.atomic, target
        self.scene([(.5, -.5, .0, .001), (6., 6., .75, .5)])
        expected = [.5, -.5, -.5, .5]
        for mode in ('minimum', 'pairBounds', 'agree', 'maskAfterWrite'):
            require(np.all(self.read(mode) == expected), mode+' lone visible lane')
        self.scene([(.5, -.5, .75, 1.)])
        require(np.all(self.read('minimum') == 65504), 'all lanes occluded')
        self.atomic = previous
        return dict(open_depth_lanes=1, recorded_bounds=expected, masked_after_write=expected,
                    hidden_rejected=True)

    def scene(self, layers):
        a = np.ascontiguousarray(layers, dtype='f4')
        self.NamedBufferSubData(self.buffer, 0, a.nbytes, a.ctypes.data)
        self.vertices = 3*len(a)

    def draw(self, mode):
        texture = self.targets[mode]
        producer, consume = self.programs[mode]
        self.Enable(0x0B71)
        if mode == 'blend':
            self.BindFramebuffer(FB, self.blend)
            self.ClearNamedFramebufferfv(self.blend, 0x1800, 0, self.empty)
            self.Enable(0x0BE2)
        else:
            self.BindFramebuffer(FB, self.atomic)
            self.ClearTexImage(texture, 0, REDUI, 0x1405, C.byref(self.empty_word))
            self.BindImageTexture(1, texture, 0, 1, 0, 0x88BA, 0x8236)
        self.UseProgram(producer)
        self.DrawArrays(4, 0, self.vertices)
        if mode == 'blend':
            self.Disable(0x0BE2)
        else:
            # Texture fetch by the consumer, texture update by the next clear.
            self.MemoryBarrier(0x8 | 0x100)
        self.Disable(0x0B71)
        self.BindFramebuffer(FB, self.output)
        self.BindTextureUnit(3 if mode == 'blend' else 2, texture)
        self.UseProgram(consume)
        self.DrawArrays(4, 0, 3)

    def pixels(self):
        data = np.empty((self.h, self.w, 4), dtype='f4')
        self.GetTextureImage(self.out, 0, 0x1908, 0x1406, data.nbytes, data.ctypes.data)
        require(not self.error() and np.isfinite(data).all(), 'GL output')
        return data

    def read(self, mode):
        self.draw(mode)
        return self.pixels()

    def reference(self, layers):
        # Render the actual Chapter 57 surface and collect entry points.
        # A previous model translation produces the tested displacement.
        # The C++ viewer is never started.
        from surface_motion import pose
        if not hasattr(self, 'control'):
            with tempfile.TemporaryDirectory(dir=ROOT/'.fixture-tmp/m01') as tmp:
                work = Path(tmp)
                vs = build(work, SOURCE.with_name('surface_motion.slang'), 'surface', [0], 'vert',
                           first_zero=True)
                fs = build(work, SOURCE.with_name('surface_motion.slang'), 'collect', [0, 1], 'frag')
            self.control = self.link([(0x8B31, vs), (0x8B30, fs)])
            self.draw_state = U()
            self.CreateBuffers(1, C.byref(self.draw_state))
            self.NamedBufferStorage(self.draw_state, 656, None, 0x100)
            self.BindBufferBase(0x8A11, 0, self.draw_state)
            self.wall = U()
            self.CreateTextures(TEX, 1, C.byref(self.wall))
            self.TextureStorage2D(self.wall, 1, 0x822E, self.w, self.h)
            self.ClearTexImage(self.wall, 0, 0x1903, 0x1406, C.byref(F(.75)))
        self.BindTextureUnit(1, self.wall)
        self.BindFramebuffer(FB, self.blend)
        self.ClearNamedFramebufferfv(self.blend, 0x1800, 0, self.empty)
        self.Enable(0x0BE2)
        self.UseProgram(self.control)
        for i, (x, y, z, a) in enumerate(layers):
            if a == 0:
                continue
            current, last = pose('still', 0, i), pose('still', 0, i)
            last[2, :2, 3] = [x, y]
            if a < 0:
                last[4, 3, 3] = -1
            packet = np.concatenate(([self.w, self.h, z, i], current.ravel(), last.ravel())).astype('f4')
            self.NamedBufferSubData(self.draw_state, 0, packet.nbytes, packet.ctypes.data)
            self.DrawArrays(4, 0, 6)
        self.Disable(0x0BE2)
        self.BindFramebuffer(FB, self.output)
        self.BindTextureUnit(3, self.targets['blend'])
        self.UseProgram(self.programs['blend'][1])
        self.DrawArrays(4, 0, 3)
        return self.pixels()

    def times(self, layers, runs=40):
        self.scene(layers)
        modes = list(MODES)
        names = (U*(runs*len(modes)))()
        self.GenQueries(len(names), names)
        jobs = []
        for i in range(-8, runs):
            for mode in modes:
                if i >= 0:
                    self.BeginQuery(0x88BF, names[len(jobs)])
                self.draw(mode)
                if i >= 0:
                    self.EndQuery(0x88BF)
                    jobs.append(mode)
            modes = modes[1:] + modes[:1]
        values = {m: [] for m in MODES}
        for mode, name in zip(jobs, names):
            ns = C.c_uint64()
            self.GetQueryObjectui64v(name, 0x8866, C.byref(ns))
            values[mode].append(ns.value/1e6)
        self.DeleteQueries(len(names), names)
        require(not self.error(), 'timing GL error')
        return {m: dict(zip(('p50', 'p95'), np.percentile(a, [50, 95]).tolist()))
                for m, a in values.items()}


def timings(b):
    b.size(1920, 1080)
    rows = {}
    for n in (1, 4, 16):
        for pattern in (['same'] if n == 1 else ['same', 'diverge']):
            layers = [(.5, -.5, .2, 1) if pattern == 'same' else
                      (i/16, -i/32, .2, 1) for i in range(n)]
            row = rows[str(n)+'_'+pattern] = b.times(layers)
            print(n, pattern, row, flush=True)
    return rows


def controls(b):
    b.size(128, 32)
    a = (.5, -.5, .2, 1)
    tiny = (.125, .5, .3, .001)
    hidden = (-3., 3., .75, 1)
    transparent = (-7., 7., .3, 0)
    bad = [(-1., 1., .3, -1), (np.nan, 0., .3, 1), (0., np.inf, .3, 1)]
    empty, reject = [65504.]*4, [-65504.]*4
    counts = dict(permutations=0, projected_pixels=0)

    def test(layers, expect, agree=None, projected=True):
        b.scene(layers)
        if projected:
            original = b.reference(layers)[4:-4, 8:-8]
            require(np.all(original == expect), 'chapter 57 control')
            counts['projected_pixels'] += original.size//4
        for mode in MODES:
            want = agree if mode == 'agree' and agree is not None else expect
            image = b.read(mode)
            require(np.all(image == want), (mode, image[0, 0], want))

    test([transparent, hidden], empty)
    test([a, a, hidden], [.5, -.5, -.5, .5])
    late = b.read('late')[0, 0].tolist()
    require(late == [-3., -.5, -.5, -3.], 'late depth negative control')
    for layers in itertools.permutations([a, tiny, hidden, transparent]):
        test(layers, [.125, -.5, -.5, -.5], reject)
        counts['permutations'] += 1
    for invalid in bad:
        for layers in ([invalid, a], [a, invalid]):
            test(layers, reject)
    # Contending fragments in a single draw. A retry limit may invalidate a
    # pixel. It must never permit a partial rectangle to enter the history.
    contention = []
    rng = np.random.default_rng(20261220)
    for n in (16, 64):
        layers = np.array([(i/32., -i/64., .2, 1.) for i in range(n)])
        expected = [0., -(n-1)/64., -(n-1)/32., 0.]
        for order, rows in [('forward', layers), ('backward', layers[::-1]),
                            ('permuted', rng.permutation(layers))]:
            b.scene(rows)
            for mode in ('blend', 'minimum', 'agree'):
                require(np.all(b.read(mode) == (reject if mode == 'agree' else expected)), mode)
            packed = b.read('pairBounds')
            lost = (packed == reject).all(axis=2)
            require(np.all(packed[~lost] == expected), 'partial CAS rectangle')
            contention.append(dict(layers=n, order=order, rejected=int(lost.sum())))
    threshold = []
    for start, span in [(0., .125), (0., .375), (0., .75),
                        (16., .25+1/1024), (16., .75-1/1024), (16.+15/1024, .25+1/1024)]:
        layers = [(start, 0., .2, 1.), (start+span, 0., .3, 1.)]
        b.scene(layers)
        reference = b.reference(layers)[4:-4, 32:-32]
        sampled = {}
        for mode in MODES:
            image = b.read(mode)
            require(np.all(image == image[0, 0]), 'spatial drift '+mode)
            lo, _, inv_hi, _ = image[0, 0].astype('f8')
            if mode == 'blend':
                require(np.all(reference == image[0, 0]), 'precision control')
            if mode in ('minimum', 'pairBounds'):
                require(lo == start and -inv_hi == start+span, 'lost fixed-point precision')
            if mode == 'agree':
                require(np.all(image == reject), 'disagreement lost')
            sampled[mode] = float(np.clip((-inv_hi-lo-.25)*2, 0., 1.))
        threshold.append(dict(start=start, separation=span, rejected_weight=sampled))
    for shift in (-32., 32., 95.):
        b.scene([(shift, 0., .2, 1.)])
        for mode in ('pairBounds', 'agree'):
            require(np.all(b.read(mode) == reject), 'narrow range overflow')
        require(np.all(b.read('minimum') == [shift, 0., -shift, 0.]), 'wide range')
    b.scene([(16384., 0., .2, 1.)])
    require(np.all(b.read('minimum') == reject), 'wide range overflow')
    return dict(**counts, samples=b.samples(), late_depth_bounds=late, with_early_depth=[.5, -.5, -.5, .5],
                contention=contention, threshold=threshold)


def report(b, checks, timing):
    return dict(spdx='GPL-3.0-or-later', gl=b.gl, card=b.card,
                shader_sha256=hashlib.sha256(SOURCE.read_bytes()).hexdigest(),
                controls=checks, timing_ms=timing, width=1920, height=1080, warmup=8, runs=40,
                scope='GPU elapsed per clear + full-screen layers + required barrier + '
                      'consuming draw. Layer inputs are screen displacements. Excludes '
                      'pose, texture fetches for materials, the identity and disocclusion '
                      'witness, history resolve, CPU time and viewer integration.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    bench = Bench()
    checks = controls(bench)
    print('PASS', checks, flush=True)
    results = report(bench, checks, timings(bench))
    if args.record:
        (HERE.parent/'evidence/motion-atomic.json').write_bytes(
            (json.dumps(results, indent=2, allow_nan=False)+'\n').encode('ascii'))
