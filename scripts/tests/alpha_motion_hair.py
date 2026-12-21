# SPDX-License-Identifier: GPL-3.0-or-later
"""Use the pan fixture's S10 locks, sorted reference, eight lanes and final composite.

Run on Windows. The geometry driver supplies an affine current/previous pose
per layer. The fragment collector and resolve are the viewer's live shaders.
Pass --timing for a separate 1080p query run without image readback.
"""
import ctypes as C
import os
from pathlib import Path
import re
import sys
from unittest.mock import patch

import numpy as np

TEST = Path(__file__).resolve().parents[1] / 'perf/test_alpha_stochastic.py'
BG = (.18, .18, .18, 0.)
BOUNDARY = np.s_[3:-3, 44:84]
VS, FS = 0x8b31, 0x8b30
U, I, P = C.c_uint, C.c_int, C.c_void_p


def once(source, old, new):
    assert source.count(old) == 1, old
    return source.replace(old, new)


def setup(size):
    text = TEST.read_text(encoding='utf-8')
    shared = re.findall(r'# <<bench-shared:begin>>\n(.*?)# <<bench-shared:end>>\n', text, re.S)
    assert len(shared) == 3
    source = '\n'.join(shared)
    # Keep only the live programs. No historical Git lookups.
    for first, last, new in (('BEFORE_REF=', '# glPolygonOffset', 'expand_before=expand'),
                             ('# The before: the shaders of OLD_REF', '# per pixel, the samples', 'VARIANT_OLD={}'),
                             ('pan_variant_old=program(', 'VARIANT_OLD[pan_variant]', 'pan_variant_old=pan_variant')):
        start = source.index(first)
        source = source[:start] + new + '\n' + source[source.index(last, start):]
    source = once(source, 'out vec2 obj; out vec2 across;', '''
out vec2 obj; out vec2 across;
uniform vec2 pose, oldPose;
out vec4 motionPrevious;
vec4 projectSurface(vec2 p, vec2 transform) {
    p.x += transform.x + transform.y * (2.0 * p.y/vp.y - 1.0);
    return vec4((p + pan) / vp * 2.0 - 1.0, z, 1.0);
}''')
    source = once(source, '  gl_Position = vec4((p + pan) / vp * 2.0 - 1.0, z, 1.0);', '''
  gl_Position = projectSurface(p, pose);
  motionPrevious = projectSurface(p, oldPose);''')
    source = once(source, '    g=slope;use(prog)', '''    g=slope;use(prog)
    uniform2f(loc(prog,b'pose'), *g['pose'])
    if prog == motion:
        uniform2f(loc(prog,b'oldPose'), *g['previous'])
        uniform2f(loc(prog,b'motionSize'), W, H)
        uniform1ui(loc(prog,b'motionKey'), g['key'])''')
    source = once(source, 'if prog in (pan_variant,pan_variant_old):', 'if prog in (pan_variant,motion):')
    source = once(source, "    with timed('total alpha'):", """    with timed('total alpha'):
        ordinary = V
        if tracked:
            begin_motion()
            V = motion
            use(V)
            for name, value in ((b'st_mode', 1), (b'st_samples', total), (b'st_samples_hw', n), (b'stoch_masks', 1)):
                uniform1i(loc(V, name), value)""")
    source = once(source, '    bits=[]\n    for it', '''        if tracked:
            end_motion()
            V = ordinary
    bits=[]
    for it''')
    source = once(source, "        _t.__exit__()\n        temporal['idx']=nxt", """        if tracked: save_depth()
        _t.__exit__()
        temporal['idx']=nxt""")
    g = {'__file__': str(TEST), '__name__': 'hair'}
    with patch.dict(os.environ, STOCH_TEST_SIZE=size), patch.object(sys, 'argv', [str(TEST)]):
        exec(compile(source, 'stochastic-shared', 'exec'), g)
    g.update(layer=g['pan_layer'], shade=g['pan_shade'], variant=g['pan_variant'])
    g['set_opaque'](1.)
    return g


class Trial:
    def __init__(self, timing):
        g = self.g = setup('1920x1080' if timing else '128x32')
        self.size = g['H'], g['W']
        self.histories = [g['new_temporal']() for _ in range(2)]
        self.camera = g['resolve_prog']
        fragment = once(g['PAN_VARIANT'], '#version 420', '''#version 420
#define main alpha_motion_surface
#define alpha_stochastic_mask alpha_motion_mask''')
        generated = g['shaders'].parent / 'slang/motion/alphaMotionF.glsl'
        g['motion'] = g['program']([(VS, g['PAN_VS']), (FS, fragment), (FS, g['helper']),
                                    (FS, g['engine']), (FS, generated.read_text(encoding='utf-8'))])
        resolve = once(g['viewer']('alphaStochasticResolveF.glsl'), '#version 420',
                       '#version 420\n#define ALPHA_MOTION 1')
        self.pose = g['program']([(VS, g['screen_vertex']), (FS, resolve),
                                  (FS, g['viewer']('stochasticResolveUtilF.glsl'))])
        self.images = [g['tex2d'](g['R32UI'], g['RED_INT'], g['UINT']) for _ in range(4)]
        self.previous = g['tex2d'](g['D24'], g['DEPTH_COMP'], g['FLOAT'])
        self.bind = g['fn']('glBindImageTexture', None, U, U, I, C.c_ubyte, I, U, U)
        self.clear = g['fn']('glClearTexImage', None, U, I, U, U, P)
        self.barrier = g['fn']('glMemoryBarrier', None, U)
        self.copy = g['fn']('glCopyImageSubData', None, U,U,I,I,I,I,U,U,I,I,I,I,I,I,I)
        g.update(begin_motion=self.start, end_motion=self.end, save_depth=self.finish,
                 uniform1ui=g['fn']('glUniform1ui', None, I, U))
        assert not g['geterror']()

    def start(self):
        g = self.g
        for i, image in enumerate(self.images[:3], 1):
            self.clear(image, 0, g['RED_INT'], g['UINT'], C.byref(U(0xffffffff)))
            self.bind(i, image, 0, 0, 0, 0x88ba, g['R32UI'])

    def end(self):
        g = self.g
        self.barrier(0x20 | 0x100)
        for i, image in enumerate(self.images, 1):
            self.bind(i, image, 0, 0, 0, 0x88b8, g['R32UI'])
        g['use'](self.pose)
        for i, image, name in ((12, g['opaque_depth'], b'depthMap'), (13, self.previous, b'sceneDepth')):
            g['bind_unit'](i, g['TEX2D'], image)
            g['uniform1i'](g['loc'](self.pose, name), i)
        g['uniform1i'](g['loc'](self.pose, b'motionHistory'), int(self.histories[1]['valid']))

    def finish(self):
        g = self.g
        for i in range(1, 5):
            self.bind(i, 0, 0, 0, 0, 0x88b8, g['R32UI'])
        self.copy(g['opaque_depth'], g['TEX2D'], 0, 0, 0, 0, self.previous, g['TEX2D'],
                  0, 0, 0, 0, g['W'], g['H'], 1)
        self.images[2], self.images[3] = self.images[3], self.images[2]

    def render(self, layers, tracked, read=True):
        g = self.g
        g.update(resolve_prog=self.pose if tracked else self.camera, tracked=tracked)
        g['stochastic'](layers, 8, 8, scene_rgba=BG, temporal=self.histories[tracked], readback=False)
        if read:
            out = np.empty((*self.size, 4), dtype='f4')
            g['readbuffer'](g['COLOR0'])
            g['readpixels'](0, 0, g['W'], g['H'], g['RGBA'], g['FLOAT'], out.ctypes.data)
            return out[:, :, :3]

    def pair(self, separate):
        # Two ten-sheet locks. The left stays put while the right moves.
        layers = []
        width = self.g['W']
        for side in (-1, 1):
            for i, (z, a, rgb, seed, glow, original) in enumerate(self.g['pan_scene']('S10')):
                strips = np.array(original['strips']).reshape(-1, 4)
                if width == 128:
                    strips = strips[(strips[:, 0] - width/2) * side >= 8]
                else:
                    strips[:, 0] += width * (.5 + .25 * side) - np.mean(strips[:, 0])
                key = (1 if side < 0 else 2) << 20 | (1 << i if separate else 1)
                geo = dict(original, strips=strips.ravel().tolist(), side=side, key=key)
                layers.append((z+.015*(side>0), a, rgb, seed+20*(side>0), glow, geo))
        return layers

    def measure(self, speed, shear, separate):
        g = self.g
        for h in self.histories:
            h.update(valid=False)
        layers = self.pair(separate)
        errors = []
        for frame in range(1, 41):
            g['TEMPORAL_FRAME'][0] = frame
            for *_, geo in layers:
                delta = speed if geo['side'] > 0 else 0
                position = delta * max(0, frame - 24)
                previous = delta * max(0, frame - 25)
                geo.update(pose=(0, position) if shear else (position, 0),
                           previous=(0, previous) if shear else (previous, 0))
            images = np.stack([self.render(layers, tracked) for tracked in (False, True)])
            if frame > 24:
                ref = g['sorted_reference'](layers, BG)[:, :, :3]
                errors.append(images.astype('f8') - ref)
        assert not g['geterror']() and np.isfinite(errors).all()
        errors = np.stack(errors)
        # Report the seam separately. A whole-image improvement can hide
        # higher frame-to-frame error exactly where the two locks meet.
        for label, region in (('left', np.s_[3:-3, 8:36]), ('right', np.s_[3:-3, 92:120]),
                              ('boundary', BOUNDARY), ('whole', np.s_[:, :])):
            patch = errors[(slice(None), slice(None), *region)]
            rms = lambda v: np.round(np.sqrt(np.mean(v*v, axis=(0, 2, 3, 4))), 7)
            spatial, step = rms(patch), rms(np.diff(patch, axis=0))
            print('shear' if shear else 'rigid', speed, 'per-sheet' if separate else 'one run', label,
                  'camera/tracked RMSE', spatial, 'step RMS', step, flush=True)
            if label == 'left':
                assert np.array_equal(*spatial) and np.array_equal(*step)
            else:
                # The camera fallback can be an exact tie.
                assert spatial[1] <= spatial[0] and step[1] <= step[0], (label, spatial, step)

    def boundary_controls(self):
        # Four full sheets keep history live around a fifth, very faint
        # strip. Its opacity alone is below the ordinary rejection gate.
        g = self.g
        h = self.histories[1]
        _, x = np.indices(self.size)

        def capture(name):
            g['bind_unit'](10, g['TEX2D'], name)
            data = np.empty((*self.size, 4), dtype='f4')
            g['getteximage'](g['TEX2D'], 0, g['RGBA'], g['FLOAT'], data.ctypes.data)
            assert not g['geterror']() and np.isfinite(data).all()
            return data

        for event in ('still', 'arrival', 'exit', 'invalid', 'move', 'uncover', 'depth'):
            h.update(valid=False)
            layers = g['pan_scene']('T3')
            z, _, rgb, _, glow, geo = layers[-1]
            layers.append((z+.05, .001, rgb, 17, glow, dict(geo)))
            strip = g['L'](.38, .001, (1., .8, .2), seed=22,
                           slope=dict(kind=1, strips=[72., 4., 0., 0.], angle=0.,
                                      period=5., tdir=(1., 0.), phase=0.))
            for i, layer in enumerate([*layers, strip]):
                layer[-1].update(pose=(0., 0.), previous=(0., 0.), key=0x100000 | 1 << i)
            if event != 'arrival':
                layers.append(strip)
            g['set_opaque'](1., {'uncover': (65, .3), 'depth': (65, .92)}.get(event))
            g['TEMPORAL_FRAME'][0] = 7
            self.render(layers, True, read=False)
            expected = (x >= 68) & (x < 76)
            if event == 'arrival':
                layers.append(strip)
            elif event == 'exit':
                layers.pop()
            elif event == 'invalid':
                strip[-1]['key'] = 0
            elif event == 'move':
                strip[-1]['pose'] = (24., 0.)
                expected |= (x >= 92) & (x < 100)
            elif event in ('uncover', 'depth'):
                expected = x >= 65
            else:
                expected = x < 0
            g['set_opaque'](1., (82, .3) if event == 'uncover' else None)
            g['TEMPORAL_FRAME'][0] = 8
            self.render(layers, True, read=False)
            cur = capture(h['cur'])
            resolved = capture(h['tex'][h['idx']])
            left = capture(h['extra'][h['idx']])[:, :, 1]
            assert np.array_equal(cur[expected], resolved[expected]), event
            assert np.all(left[expected] == 1) and np.all(left[~expected] == 0), event
            hits = int(expected[BOUNDARY].sum())
            assert bool(hits) == (event != 'still'), event
            print('boundary', event, 'current-only pixels', hits, 'of', expected[BOUNDARY].size)
        g['set_opaque'](1.)

    def timing(self):
        g = self.g
        layers = self.pair(True)
        for *_, geo in layers:
            geo.update(pose=(0, 0), previous=(0, int(geo['side'] > 0)))
        g['TIMERS'] = {}
        attempts = 64
        order = []
        for frame in range(1, attempts+1):
            g['TEMPORAL_FRAME'][0] = frame
            for tracked in ((False, True) if frame % 2 else (True, False)):
                self.render(layers, tracked, read=False)
                order.append(tracked)
        timers = g['read_timers']()
        for name in ('total alpha', 'blend'):
            ms = np.array(timers[name]) / 1e6
            print(name, 'camera/tracked medians ms',
                  *(round(float(np.median(ms[np.array(order) == v][16:])), 5) for v in (False, True)))
        assert not g['geterror']()


if __name__ == '__main__':
    benchmark = '--timing' in sys.argv
    trial = Trial(benchmark)
    if benchmark:
        trial.timing()
    else:
        trial.boundary_controls()
        for split in (True, False):
            for step, pose in ((1, False), (1, True), (.5, True), (-1, True), (1.5, True)):
                trial.measure(step, pose, split)
