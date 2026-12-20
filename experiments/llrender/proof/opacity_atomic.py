# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare separate and fused motion during eight-lane stochastic transmittance."""
import argparse
import ctypes as C
import hashlib
import json
from pathlib import Path
import runpy
import sys
import tempfile
from unittest.mock import patch

import numpy as np

from motion_atomic import ROOT, SCREEN, FB, TEX, ARRAY, COLOR, DEPTH, REDUI, I, U, P, F, B, S, require
from surface_motion import pose
from transmission_test import build

HERE = Path(__file__).resolve().parent
SHADERS = HERE.parent/'shaders'
VIEWER = ROOT/'indra/newview/app_settings/shaders/class1/deferred'
VS, FS, MS, SSBO = 0x8B31, 0x8B30, 0x9100, 0x90D2
MODES = ('opacity', 'separate', 'dual', 'fused')
STRIDE, RUNS, WARMUP = 768, 40, 8
UNITS = -1., -5.
GUARD = '''#version 460
layout(location=1) in vec3 uv;
layout(location=2) flat in vec4 m;
layout(binding=9) uniform sampler2DArray opacityMap;
out vec4 c;
int alpha_stochastic_mask(float a);
void main() {
    float opacity=textureLod(opacityMap,uv,0).r*m.x;
    float a=max(0.,m.y*max(opacity,min(1.,m.z*(1.-m.w))));
    if(any(isnan(m))||any(isinf(m))) a=uintBitsToFloat(0x7fc00000u);
    c=vec4(0,0,0,a);
    gl_SampleMask[0]=alpha_stochastic_mask(a);
}'''


def sources():
    tmp = ROOT/'.fixture-tmp/m01'
    tmp.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=tmp) as folder:
        work = Path(folder)
        vs = build(work, SHADERS/'opacity_atomic_vertex.slang', 'panes', [8], 'vert', first_zero=True)
        stages = {}
        for name, slots in dict(opacityOnly=[9], motionOnly=[9], fused=[1, 9], dual=[9],
                                readOpacity=[10], readSeparate=[3, 10], readFused=[2, 10],
                                readDual=[10, 11], lanes=[10], seedDepth=[]).items():
            fs = build(work, SHADERS/'opacity_atomic.slang', name, slots, 'frag')
            producer = 9 in slots
            require(not producer or 'early_fragment_tests' in fs, 'depth order '+name)
            require(('imageAtomicCompSwap' in fs) == (name == 'fused'), 'atomic '+name)
            stages[name] = [(VS, vs if producer else SCREEN), (FS, fs)]
        stages['resident'] = [(VS, vs), (FS, GUARD)] + [
            (FS, '#version 460\n'+(VIEWER/file).read_text(encoding='utf-8').replace('/*[EXTRA_CODE_HERE]*/', ''))
            for file in ('alphaStochasticF.glsl', 'stochasticSampleF.glsl')]
        return stages


class Bench:
    def __init__(self):
        stages = sources()
        with patch.object(sys, 'argv', [__file__]):
            gl = runpy.run_path(str(ROOT/'scripts/perf/gl_test_context.py'))
        self.gl = gl['get_string'](0x1F02).decode()
        self.card = gl['get_string'](0x1F01).decode()
        self.program = {k: gl['program'](v) for k, v in stages.items()}
        for name, args in dict(CreateTextures=(U,I,P), TextureStorage2D=(U,I,U,I,I),
            TextureStorage2DMultisample=(U,I,U,I,I,B), TextureStorage3D=(U,I,U,I,I,I),
            TextureSubImage3D=(U,I,I,I,I,I,I,I,U,U,P), TextureParameteri=(U,U,I),
            CreateFramebuffers=(I,P), NamedFramebufferTexture=(U,U,U,I),
            NamedFramebufferDrawBuffers=(U,I,P), ClearNamedFramebufferfv=(U,U,I,P),
            BindFramebuffer=(U,U), ClearTexImage=(U,I,U,U,P), BindImageTexture=(U,U,I,B,I,U,U),
            BindTextureUnit=(U,U), MemoryBarrier=(U,), CreateBuffers=(I,P),
            NamedBufferStorage=(U,S,P,U), NamedBufferSubData=(U,S,S,P), BindBufferRange=(U,U,U,S,S),
            CreateVertexArrays=(I,P), BindVertexArray=(U,), Viewport=(I,I,I,I), DepthMask=(B,),
            DepthFunc=(U,), Enable=(U,), Disable=(U,), BlendEquationi=(U,U), UseProgram=(U,),
            BlendFuncSeparate=(U,U,U,U), PolygonOffset=(F,F), ProgramUniform1i=(U,I,I),
            DrawArrays=(U,I,I), GetTextureImage=(U,I,U,U,I,P), GenQueries=(I,P), BeginQuery=(U,U),
            EndQuery=(U,), GetQueryObjectui64v=(U,U,P), DeleteQueries=(I,P)).items():
            setattr(self, name, gl['fn']('gl'+name, None, *args))
        self.status = gl['fn']('glCheckNamedFramebufferStatus', U, U, U)
        self.error = gl['fn']('glGetError', U)
        resident = self.program['resident']
        loc = gl['fn']('glGetUniformLocation', I, U, C.c_char_p)
        self.ProgramUniform1i(resident, loc(resident, b'st_mode'), 1)
        self.ProgramUniform1i(resident, loc(resident, b'stoch_masks'), 7)
        vao = U()
        self.CreateVertexArrays(1, C.byref(vao))
        self.BindVertexArray(vao)
        self.buffer = U()
        self.CreateBuffers(1, C.byref(self.buffer))
        self.NamedBufferStorage(self.buffer, STRIDE*128, None, 0x100)
        self.empty = (F*4)(*[65504]*4)
        self.clear = (F*4)(1, 0, 0, 0)
        self.empty_word = U(0xffffffff)
        self.Enable(0x809D)  # multisample
        self.BlendFuncSeparate(0, 0x0303, 0, 0x0303)
        self.BlendEquationi(1, 0x8007)
        pattern = np.full((2, 64, 64), 255, 'u1')
        y, x = np.indices((64, 64))
        pattern[1] = np.where((x+3*y) % 4, 0, 255)
        self.pattern = U()
        self.CreateTextures(ARRAY, 1, C.byref(self.pattern))
        self.TextureStorage3D(self.pattern, 1, 0x8229, 64, 64, 2)
        self.nearest(self.pattern)
        self.TextureSubImage3D(self.pattern, 0, 0, 0, 0, 64, 64, 2, 0x1903, 0x1401, pattern.ctypes.data)
        self.BindTextureUnit(9, self.pattern)
        require(not self.error(), 'setup')

    def nearest(self, texture):
        self.TextureParameteri(texture, 0x2801, 0x2600)
        self.TextureParameteri(texture, 0x2800, 0x2600)

    def size(self, w, h, checks=False):
        self.w, self.h = w, h
        self.Viewport(0, 0, w, h)

        def image(fmt, target=TEX):
            obj = U()
            self.CreateTextures(target, 1, C.byref(obj))
            if target == MS:
                self.TextureStorage2DMultisample(obj, 8, fmt, w, h, 1)
            elif target == ARRAY:
                self.TextureStorage3D(obj, 1, fmt, w, h, 2)
            else:
                self.TextureStorage2D(obj, 1, fmt, w, h)
            if target != MS:
                self.nearest(obj)
            return obj

        def target(*colours, depth=None):
            f = U()
            self.CreateFramebuffers(1, C.byref(f))
            for k, texture in enumerate(colours):
                self.NamedFramebufferTexture(f, COLOR+k, texture, 0)
            if depth:
                self.NamedFramebufferTexture(f, DEPTH, depth, 0)
            self.NamedFramebufferDrawBuffers(f, len(colours), (U*len(colours))(
                *[COLOR+i for i in range(len(colours))]))
            require(self.status(f, FB) == 0x8CD5, 'incomplete framebuffer')
            return f

        self.trans = image(0x822F, MS)
        self.depth = image(0x81A6, MS)
        self.ms_bounds = image(0x881A, MS)
        self.single_bounds = image(0x881A)
        self.pair = image(0x8236, ARRAY)
        self.out = image(0x8814)
        self.opacity = target(self.trans, depth=self.depth)
        self.dual = target(self.trans, self.ms_bounds, depth=self.depth)
        self.separate = target(self.single_bounds, depth=image(0x81A6))
        self.output = target(self.out)
        if checks:
            self.raw = [image(0x8814) for _ in range(4)]
            self.raw_fbo = target(*self.raw)
        self.BindTextureUnit(2, self.pair)
        self.BindTextureUnit(3, self.single_bounds)
        self.BindTextureUnit(10, self.trans)
        self.BindTextureUnit(11, self.ms_bounds)
        self.BindImageTexture(1, self.pair, 0, 1, 0, 0x88BA, 0x8236)
        require(not self.error(), 'buffers')

    def prepare(self, panels, grid=(1, 1), depth=.75, partial=False):
        records, groups = [], []
        for i, p in enumerate(panels):
            now, before = pose('still', 0, 0), pose('still', 0, 0)
            for state in (now, before):
                state[4, 0, 0], state[4, 1, 1] = 2/self.w, 2/self.h
            before[2, :2, 3] = p.get('shift', (0., 0.))
            before[0, 0, 3], before[1, 0, 3] = p.get('joints', (0., 0.))
            before[4, 3, 3] = p.get('previous_w', 1.)
            rect = p.get('rect', (0., 0., self.w, self.h))
            material = p.get('material', (.5, 1., 0., 0.))
            row = np.concatenate(([self.w, self.h, p.get('z', 0.), 0.], now.ravel(),
                                  before.ravel(), rect, material, grid, [p.get('lace', 0)], np.zeros(17)))
            rank = p.get('rank', 0)
            if not groups or groups[-1][0] != rank:
                groups.append([rank, i, 0])
            groups[-1][2] += 1
            records.append(row)
        self.groups, self.vertices = groups, 6*grid[0]*grid[1]
        data = np.array(records, dtype='f4')
        require(data.nbytes == STRIDE*len(panels), 'panel ABI')
        self.NamedBufferSubData(self.buffer, 0, data.nbytes, data.ctypes.data)
        self.DepthMask(1)
        for fbo in (self.opacity, self.separate):
            self.ClearNamedFramebufferfv(fbo, 0x1801, 0, C.byref(F(depth)))
        if partial:
            self.BindFramebuffer(FB, self.opacity)
            self.Enable(0x0B71)
            self.DepthFunc(0x0207)
            self.UseProgram(self.program['seedDepth'])
            self.DrawArrays(4, 0, 3)
        self.DepthMask(0)
        self.DepthFunc(0x0203)  # LEQUAL
        require(not self.error(), 'geometry/depth')

    def submit(self, name):
        self.UseProgram(self.program[name])
        for rank, first, count in self.groups:
            self.BindBufferRange(SSBO, 8, self.buffer, first*STRIDE, count*STRIDE)
            self.PolygonOffset(-1/256, UNITS[0]+rank*UNITS[1])
            self.DrawArrays(4, 0, count*self.vertices)

    def draw(self, mode):
        self.Enable(0x0B71)
        self.Enable(0x8037)
        self.Enable(0x0BE2)
        fbo = self.dual if mode == 'dual' else self.opacity
        self.BindFramebuffer(FB, fbo)
        self.ClearNamedFramebufferfv(fbo, 0x1800, 0, self.clear)
        if mode == 'dual':
            self.ClearNamedFramebufferfv(fbo, 0x1800, 1, self.empty)
        if mode == 'fused':
            self.ClearTexImage(self.pair, 0, REDUI, 0x1405, C.byref(self.empty_word))
        self.BlendEquationi(0, 0x8006)
        self.submit('opacityOnly' if mode in ('opacity', 'separate') else mode)
        if mode == 'fused':
            self.MemoryBarrier(0x8 | 0x20 | 0x100)  # sample, image and texture update
        if mode == 'separate':
            self.BindFramebuffer(FB, self.separate)
            self.ClearNamedFramebufferfv(self.separate, 0x1800, 0, self.empty)
            self.BlendEquationi(0, 0x8007)
            self.submit('motionOnly')
        self.Disable(0x0BE2)
        self.Disable(0x8037)
        self.Disable(0x0B71)
        self.BindFramebuffer(FB, self.output)
        self.UseProgram(self.program['read'+('Opacity' if mode == 'resident' else mode.capitalize())])
        self.DrawArrays(4, 0, 3)

    def pixels(self, tex):
        data = np.empty((self.h, self.w, 4), dtype='f4')
        self.GetTextureImage(tex, 0, 0x1908, 0x1406, data.nbytes, data.ctypes.data)
        require(not self.error() and np.isfinite(data).all(), 'nonfinite or GL error')
        return data

    def check(self, mode):
        self.draw(mode)
        self.BindFramebuffer(FB, self.raw_fbo)
        self.UseProgram(self.program['lanes'])
        self.DrawArrays(4, 0, 3)
        both = np.concatenate([self.pixels(t) for t in self.raw], axis=2)
        return self.pixels(self.out), both.reshape(self.h, self.w, 8, 2)


def controls(b):
    b.size(128, 32, True)
    evidence = {}
    interior = np.s_[2:-2, 4:-4]

    def trial(name, panels, *, match=True, **kwargs):
        b.prepare(panels, **kwargs)
        resident, raw = b.check('resident')
        require(np.all(raw[:, :, :, 1] == 0.), name+' glow')
        values = {}
        for mode in MODES:
            output, samples = b.check(mode)
            delta = np.count_nonzero(samples != raw)
            require(delta == 0, (name, mode, 'changed opacity or glow samples', delta))
            require(np.array_equal(output[:, :, 3], resident[:, :, 3]), name+' mean')
            values[mode] = output[:, :, :3]
        fused = values['fused']
        dual = values['dual']
        single = values['separate']
        difference = np.max(np.abs(fused-dual), axis=2)
        if match:
            require(difference.max() < .00001, (name, 'motion mismatch', difference.max(),
                    np.argwhere(difference > .00001)[:4]))
        evidence[name] = dict(panels=len(panels), lanes=int(raw.size//2), changed_channels=0,
            partial_pixels=int(np.count_nonzero(np.ptp(raw[:, :, :, 0], axis=2))),
            fused_dual_disagree=int((difference >= .00001).sum()),
            separate_dual_disagree=int((np.max(np.abs(single-dual), axis=2) >= .00001).sum()),
            fused_uncovered=int((fused[:, :, 2] < 0.).sum()),
            fused_rejected=int((fused[:, :, 2] >= .75).sum()))
        return fused, raw[:, :, :, 0]

    pane = dict(shift=(.5, 0.))
    hidden = dict(shift=(1., 1.), z=.75)
    a, t = trial('one_lane', [pane, hidden], depth=.25, partial=True)
    require(np.all(t[:, :, :7] == 1) and np.all(t[:, :, 7] == .5), 'one open depth lane')
    require(np.all(a[interior] == [.5, 0., 0.]), 'one lane motion')
    require(evidence['one_lane']['separate_dual_disagree'] == b.w*b.h, 'centre control')
    a, t = trial('hidden', [hidden], depth=.25, partial=True)
    require(np.all(t == 1) and np.all(a[:, :, 2] == -1.), 'occluded contribution')
    a, t = trial('silhouette', [dict(rect=(20.75, 4.25, 117.25, 27.75), shift=(.25, -.25))])
    require(evidence['silhouette']['partial_pixels'] > 0 and
            evidence['silhouette']['separate_dual_disagree'] > 0, 'edge control')
    require(np.array_equal(np.any(t < 1., axis=2), a[:, :, 2] >= 0.), 'edge motion coverage')
    a, t = trial('coincident', [pane, dict(shift=(-.5, 0.), rank=1)], depth=.5)
    require(np.all(t == .25) and np.all(a[interior] == [0., 0., 1.]), 'overlap')
    # An unranked surface four D24 steps behind a wall fails. The next
    # coincident rank pulls the same plane five more units towards us.
    rank = dict(z=8./(1 << 24), shift=(-.5, 0.))
    a, t = trial('rank', [dict(rank, shift=(.5, 0.)), dict(rank, rank=1)], depth=.5)
    require(np.all(t == .5) and np.all(a[interior] == [-.5, 0., 0.]), 'rank depth')
    a, t = trial('ineligible', [dict(shift=(4.,0.), material=m) for m in
                  [(0.,1.,0.,0.), (0.,1.,.5,1.), (1.,0.,1.,0.), (1.,np.nan,0.,0.)]])
    require(np.all(t == 1) and np.all(a[:, :, 2] == -1.), 'zero output or invalid alpha')
    a, t = trial('glare', [dict(shift=(.5,0.), material=(0.,.5,.5,0.))])
    require(np.all(t == .75) and np.all(a[interior] == [.5, 0., 0.]), 'clear reflective material')
    a, t = trial('faint_lace', [dict(shift=(.25,0.), lace=1, material=(.001,1.,0.,0.))])
    require(int((a[:, :, 2] == 0.).sum()) == b.w*b.h//4, 'textured mask')
    require(np.array_equal(np.any(t < 1., axis=2), a[:, :, 2] >= 0.), 'lace coverage')
    a, t = trial('joint_blend', [dict(joints=(-2.,2.))], grid=(8, 4))
    expected = -1+2*(np.arange(b.h)+.5)/b.h
    require(np.all(a[:, 2:-2, 0] == expected[:, None]) and np.all(t == .5), 'rigged motion')
    a, t = trial('mixed_motion', [pane, dict(joints=(-2.,2.), lace=1)], grid=(8,4))
    require(np.any(a[:, :, 2] >= .75) and np.any(a[:, :, 2] == 0.), 'mixed movement')
    small = dict(joints=(-2.,2.), rect=(48., 8., 80., 24.))
    a, t = trial('subpixel', [small, dict(small, lace=1, shift=(.25, 0.))], grid=(64,32))
    require(np.count_nonzero(t[:, :, 0] < 1.) == 512, 'subpixel footprint')
    trial('fractional', [dict(shift=(.125*i, -.125*i), material=(.1*(i+1),.7,0.,0.))
                         for i in range(6)], grid=(8,4))
    for label, kwargs in [('missing_pose', dict(previous_w=-1)), ('bad_pose', dict(shift=(np.nan, 0.))),
                          ('range', dict(shift=(32., 0.)))]:
        a, t = trial(label, [pane, kwargs], match=label != 'range')
        require(np.all(a[:, :, 2] >= .75) and np.all(t == .25), label)
    a, t = trial('saturated', [pane]*63 + [dict(shift=(-.5,0.))])
    require(np.all(t == 0) and np.all(a[interior] == [0., 0., 1.]), 'saturated order')
    for reverse in (False, True):
        stack = [dict(shift=(i/32., -i/64.)) for i in range(64)]
        if reverse:
            stack.reverse()
        a, t = trial('reverse' if reverse else 'forward', stack)
        require(np.all(t == 0) and np.all(a[interior][:, :, :2] == [63/64., -63/128.]), 'contention')
    print('PASS', len(evidence), 'cases,', sum(r['lanes'] for r in evidence.values()),
          'lanes per path, unchanged RG16F', flush=True)
    return evidence


def measure(b, layers, grid):
    b.prepare(layers, grid=grid)
    modes = list(MODES)
    queries = (U*(RUNS*len(modes)))()
    b.GenQueries(len(queries), queries)
    order = []
    for i in range(-WARMUP, RUNS):
        for mode in modes:
            if i >= 0:
                b.BeginQuery(0x88BF, queries[len(order)])
            b.draw(mode)
            if i >= 0:
                b.EndQuery(0x88BF)
                order.append(mode)
        modes = modes[1:] + modes[:1]
    samples = {m: [] for m in MODES}
    for query, mode in zip(queries, order):
        elapsed = C.c_uint64()
        b.GetQueryObjectui64v(query, 0x8866, C.byref(elapsed))
        samples[mode].append(elapsed.value / 1e6)
    b.DeleteQueries(len(queries), queries)
    require(not b.error(), 'GPU timing')
    return {mode: dict(zip(('p50', 'p95'), np.percentile(values, [50, 95]).tolist()))
            for mode, values in samples.items()}


def timings(b):
    b.size(1920, 1080)
    rows = {}
    for name, count, grid in [('one', 1, (1, 1)), ('same', 4, (1, 1)), ('different', 4, (1, 1)),
                              ('lace', 4, (1, 1)), ('hidden', 4, (1, 1)), ('deep', 16, (1, 1)),
                              ('rigged', 4, (160, 90)), ('rigged_lace', 4, (160, 90)),
                              ('rigged_dense', 4, (640, 360)), ('rigged_small', 4, (640, 360))]:
        panels = []
        for i in range(count):
            step = 1 if name == 'same' else i+1
            rig = name.startswith('rigged')
            panels.append(dict(shift=(step*.125, -step*.0625),
                               rect=(720.,270.,1200.,810.) if name == 'rigged_small' else (0.,0.,b.w,b.h),
                               joints=(-step, step) if rig else (0., 0.),
                               material=(.25, 1., 0., 0.), lace=int(name.endswith('lace')),
                               z=.75 if name == 'hidden' and i > 0 else .125))
        row = measure(b, panels, grid)
        rows[name] = dict(layers=count, triangles_per_pass=2*count*grid[0]*grid[1],
                          grid=grid, rect=panels[0]['rect'], ms=row)
        print(name, *(f'{m}={row[m]["p50"]:.4f}/{row[m]["p95"]:.4f}' for m in MODES), flush=True)
    return rows


def digest():
    files = [SHADERS/name for name in ('opacity_atomic.slang', 'opacity_atomic_io.slang',
             'opacity_atomic_vertex.slang', 'surface_motion.slang', 'motion_atomic.slang',
             'material_response.slang')]
    files += [VIEWER/'alphaStochasticF.glsl', VIEWER/'stochasticSampleF.glsl']
    return {f.name: hashlib.sha256(f.read_bytes()).hexdigest() for f in files}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group()
    group.add_argument('--record', action='store_true')
    group.add_argument('--check-only', action='store_true')
    args = parser.parse_args()
    bench = Bench()
    checks = controls(bench)
    if not args.check_only:
        rows = timings(bench)
        if args.record:
            result = dict(spdx='GPL-3.0-or-later', gl=bench.gl, card=bench.card,
                shader_sha256=digest(), checks=checks, check_size=[128, 32], timed_size=[1920, 1080],
                runs=RUNS, warmup=WARMUP, timings=rows,
                scope='GL_TIME_ELAPSED clear, total opacity, motion, barriers and one consuming draw '
                      'including eight transmittance loads. Pre-existing opaque depth, pose data '
                      'and texture data prepared before timing. No stochastic depth draw, shaded '
                      'accumulation, identity, per-layer depth correspondence or history filtering. '
                      'Separate has one single-sample motion draw. Dual adds a multisample MIN '
                      'attachment. Fused updates two single-sample R32UI array layers with bounded CAS. '
                      'Checks compare red and green per lane with resident mode 1 mask and finite '
                      'guards using the fixture material. Bounds comparison uses midpoint and span.')
            (HERE.parent/'evidence/opacity-atomic.json').write_bytes(
                (json.dumps(result, indent=2, allow_nan=False)+'\n').encode('ascii'))
