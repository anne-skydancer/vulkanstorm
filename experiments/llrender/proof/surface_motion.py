# SPDX-License-Identifier: GPL-3.0-or-later
"""GPU test of two-pose reprojection and history validation for transparent layers."""
import argparse
import ctypes as C
import hashlib
import json
from pathlib import Path
import tempfile

import numpy as np

from glass_texture import BG, harness, metrics
from transmission_test import build

HERE = Path(__file__).resolve().parent
SLANG = HERE.parent/'shaders/surface_motion.slang'
SCRATCH = HERE.parents[2]/'.fixture-tmp/m01'
W, H = 128, 32
STILL, MOVING = 96, 32
VS, FS = 0x8B31, 0x8B30
U, I, P, S = C.c_uint, C.c_int, C.c_void_p, C.c_ssize_t


def require(ok, label):
    if not ok:
        raise AssertionError(label)


def shader_sources():
    SCRATCH.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=SCRATCH) as tmp:
        work = Path(tmp)
        return (build(work, SLANG, 'surface', [0], 'vert', first_zero=True),
                build(work, SLANG, 'collect', [0, 1], 'frag'),
                build(work, SLANG, 'validate', [2, 3, 4], 'frag'),
                build(work, SLANG, 'middleWins', [5], 'frag'))


def replace_once(text, before, after):
    require(text.count(before) == 1, 'fixture interface changed '+before)
    return text.replace(before, after)


def experimental_resolve(source):
    # Keep the camera veto, alpha, grain, clamp and Catmull-Rom logic in
    # the real viewer shader. Change the history coordinate only in memory.
    source = replace_once(source, 'void main()', '''
layout(binding=12) uniform sampler2D trial_motion;
void main()''')
    return replace_once(source, 'float last_total = st_last_total(puv, size);', '''
    vec4 motion = texelFetch(trial_motion, px, 0);
    if (!(motion.a > 0.0) || !stoch_finite4(motion))
    {
        write_out(cur, total, 1.0);
        return;
    }
    puv = (vec2(px) + 0.5 + motion.xy) / vec2(size);
    slid_px = max(slid_px, motion.z);
    float last_total = st_last_total(puv, size);''')


def pose(kind, t, layer):
    # Two joint transforms, model, view and projection, uploaded as rows.
    m = np.stack([np.eye(4, dtype='f4') for _ in range(5)])
    if kind == 'rigid':
        m[2, 0, 3] = t
    if kind == 'rigged':
        m[0, 0, 3], m[1, 0, 3] = -4*t, 4*t
    if kind == 'middle' and layer == 1:
        m[2, 0, 3] = t
    if kind in ('camera', 'subpixel', 'mixed'):
        m[3, 0, 3] = t if kind == 'camera' else .5*t
    if kind == 'mixed':
        m[2, 0, 3] = .5*t
    m[4, 0] = [2/W, 0, 0, -1]
    m[4, 1] = [0, 2/H, 0, -1]
    return m


class Trial:
    def __init__(self):
        vs, collect, validate, wins = shader_sources()
        g = self.g = harness()
        require((g['W'], g['H']) == (W, H), 'unexpected viewport')
        # Feed the exact same posed vertices to the sorted reference,
        # stochastic passes and motion metadata pass.
        def fragment(name):
            return replace_once(g[name], 'in vec2 obj; in vec2 across;',
                                 'layout(location=0) in vec2 obj; layout(location=1) in vec2 across;')
        g['pan_variant'] = g['variant'] = g['program'](
            [(VS, vs), (FS, fragment('PAN_VARIANT')), (FS, g['helper']), (FS, g['engine'])])
        g['pan_shade'] = g['shade'] = g['program']([(VS, vs), (FS, fragment('PAN_SHADE'))])
        self.collect = g['program']([(VS, vs), (FS, collect)])
        self.validate = g['program']([(VS, g['screen_vertex']), (FS, validate)])
        self.wins = g['program']([(VS, g['screen_vertex']), (FS, wins)])
        self.control = g['resolve_prog']
        self.candidate = g['program']([(VS, g['screen_vertex']),
            (FS, experimental_resolve(g['viewer']('alphaStochasticResolveF.glsl'))),
            (FS, g['viewer']('stochasticResolveUtilF.glsl'))])
        fn = g['fn']
        self.ubo = U()
        fn('glCreateBuffers', None, I, P)(1, C.byref(self.ubo))
        fn('glNamedBufferStorage', None, U, S, P, U)(self.ubo, 656, None, 0x0100)
        fn('glBindBufferBase', None, U, U, U)(0x8A11, 0, self.ubo)
        self.upload = fn('glNamedBufferSubData', None, U, S, S, P)
        self.equation = fn('glBlendEquationi', None, U, U)
        self.draw_buffers = fn('glDrawBuffers', None, I, P)
        self.read_texture = fn('glGetTextureImage', None, U, I, U, U, I, P)
        old_layer = g['pan_layer']

        def draw(prog, z, *args, slope, **kwargs):
            packet = slope['packet']
            self.upload(self.ubo, 0, packet.nbytes, packet.ctypes.data)
            g['LAYER_SCISSOR'] = slope.get('scissor')
            old_layer(prog, z, *args, slope=slope, **kwargs)
            g['LAYER_SCISSOR'] = None

        g['layer'] = g['pan_layer'] = draw

        def tex(fmt):
            return g['tex2d'](g[fmt], g['RGBA'], g['FLOAT'])

        def target(*textures):
            return g['fbo'](*[(g['COLOR0']+i, g['TEX2D'], t) for i, t in enumerate(textures)])

        self.bounds = tex('RGBA16F')
        self.prediction = tex('RGBA32F')
        self.observed = [tex('RGBA32F') for _ in range(2)]
        self.fbos = [target(self.bounds, previous, self.prediction) for previous in self.observed]
        # The resolve must use the exact coordinate validated by the gate.
        self.motion = tex('RGBA32F')
        self.output = target(self.motion)
        self.index = 0

    def texture(self, t):
        g = self.g
        out = np.empty((H, W, 4), dtype='f4')
        self.read_texture(t, 0, g['RGBA'], g['FLOAT'], out.nbytes, out.ctypes.data)
        require(np.isfinite(out).all(), 'nonfinite output')
        return out

    def begin(self):
        g = self.g
        self.index = 0
        g['bindfbo'](g['FB'], self.fbos[self.index])
        g['drawbuffer'](g['COLOR1'])
        g['clearf'](0, [0.]*4)
        g['set_opaque'](1.)
        self.histories = [g['new_temporal']() for _ in range(2)]

    def metadata(self, layers):
        g = self.g
        self.index ^= 1
        g['bindfbo'](g['FB'], self.fbos[self.index])
        self.draw_buffers(3, (U*3)(g['COLOR0'], g['COLOR1'], g['COLOR2']))
        g['clearf'](0, [65504.]*4)
        g['clearf'](1, [0.]*4)
        g['clearf'](2, [0.]*4)
        g['disable'](g['DEPTH_TEST'])
        g['disable'](g['POLY_OFFSET'])
        g['enable'](g['BLEND'])
        g['blendsep'](g['ONE'], g['ONE'], g['ONE'], g['ONE'])
        self.equation(0, 0x8007)  # GL_MIN, others GL_FUNC_ADD
        g['bind_unit'](1, g['TEX2D'], g['opaque_depth'])
        for z, a, rgb, seed, glow, geo in layers:
            if a > 0:
                g['layer'](self.collect, z, a, rgb, seed, slope=geo)
        self.equation(0, 0x8006)
        g['disable'](g['BLEND'])
        g['bindfbo'](g['FB'], self.output)
        g['use'](self.validate)
        for unit, tex in enumerate((self.bounds, self.prediction, self.observed[1-self.index]), 2):
            g['bind_unit'](unit, g['TEX2D'], tex)
        g['draw'](4, 0, 3)
        g['bind_unit'](12, g['TEX2D'], self.motion)
        g['enable'](g['DEPTH_TEST'])
        require(g['geterror']() == 0, 'metadata error')

    def render(self, layers, camera_dx, frame):
        g = self.g
        g['TEMPORAL_FRAME'][0] = frame
        self.metadata(layers)
        images = []
        for prog, history in zip((self.control, self.candidate), self.histories):
            history['reproj'] = g['pan_reproj']((camera_dx, 0))
            g['resolve_prog'] = prog
            g['stochastic'](layers, 8, 8, scene_rgba=BG, temporal=history, readback=False)
            pixels = np.empty((H, W, 4), dtype='f4')
            g['readbuffer'](g['COLOR0'])
            g['readpixels'](0, 0, W, H, g['RGBA'], g['FLOAT'], pixels.ctypes.data)
            require(np.isfinite(pixels).all(), 'non-finite framebuffer')
            images.append(pixels)
        return images

    def rejection(self, candidate):
        history = self.histories[candidate]
        return self.texture(history['extra'][history['idx']])[:, :, 1]

    def scene(self, kind, t, fault=''):
        layers = self.g['pan_scene']('T3')
        for i, (z, a, rgb, seed, glow, geo) in enumerate(layers):
            current, last = pose(kind, t, i), pose(kind, max(0, t-1), i)
            slot = i
            if i == 1:
                if fault == 'overflow':
                    slot = 4
                if fault == 'duplicate':
                    slot = 0
                if fault == 'behind':
                    last[4, 3, 3] = -1
                if fault == 'nan':
                    last[2, 0, 3] = np.nan
                if fault == 'wrong_depth':
                    last[2, 2, 3] = .1
                if fault == 'replacement':
                    slot = 3
                    geo['phase'] += 2
            packet = np.concatenate(([W, H, z, slot], current.ravel(), last.ravel())).astype('f4')
            require(packet.nbytes == 656, 'pose ABI')
            geo['packet'] = packet
        return layers

    def compare(self, kind):
        self.begin()
        frames = []
        veto = []
        error = 0.
        step = {'camera': 1., 'subpixel': .5, 'mixed': .5}.get(kind, 0.)
        for frame in range(1, STILL+MOVING+1):
            t = max(0, frame-STILL)
            layers = self.scene(kind, t)
            control, candidate = self.render(layers, step if t else 0., frame)
            if not t:
                require(np.array_equal(control, candidate), 'stationary drift')
                continue
            ref = self.g['sorted_reference'](layers, BG)
            # Screen-fixed ROI. Evaluate each moving image against its
            # contemporaneous sorted reference, including deformations.
            region = np.s_[4:-4, 40:-8]
            frames.append([im[region][:, :, :3].astype('f8') for im in (control, candidate, ref)])
            veto.append([self.rejection(i)[region] for i in range(2)])
            motion = self.texture(self.motion)[region]
            require(np.all(motion[:, :, 3] == 1), kind+' unmapped')
            dx = -(np.arange(4, H-4)+.5-16)/16 if kind == 'rigged' else np.full(H-8,
                 -.5 if kind in ('middle', 'subpixel') else -1.)
            expected = np.stack((dx, np.zeros_like(dx), np.full_like(dx, kind == 'middle')), axis=1)
            error = max(error, float(np.max(np.abs(motion[:, :, :3]-expected[:, None, :]))))
        require(error <= .001, kind+' incorrect displacement')
        control, candidate, ref = np.stack(frames, axis=1)
        if kind in ('camera', 'subpixel'):
            require(np.array_equal(control, candidate), kind+' camera drift')
        if kind == 'middle':
            require(np.all(np.stack(veto)[:, 1] == 1), 'middle layer veto')
        report = dict(control=metrics(control, ref), candidate=metrics(candidate, ref),
                      max_motion_error_px=error, changed_rgb=int((candidate != control).sum()),
                      mean_rejection=np.mean(veto, axis=(0, 2, 3), dtype='f8').tolist())
        print(kind, *(round(report[p][k], 6) for p in ('control', 'candidate')
                      for k in ('rmse', 'contrast_gain')), report['mean_rejection'], flush=True)
        return report

    def transition(self, name):
        self.begin()
        g = self.g
        covered = name in ('occluded', 'lobe')
        if covered:
            g['set_opaque'](1., (W//2, .5))
        old = self.scene('still', 0)
        for frame in range(1, 9):
            self.render(old, 0., frame)
        if covered:
            g['set_opaque'](1.)
        if name == 'reset':
            for history in self.histories:
                history['valid'] = False
        kind = 'subpixel' if name == 'lobe' else 'still'
        layers = self.scene(kind, 1, name)
        dx = .5 if name == 'lobe' else 0.
        a, b = self.render(layers, dx, 9)
        control, candidate = (self.rejection(i) for i in range(2))
        expected = np.ones((H, W), bool)
        if covered:
            # At a half-pixel translation, x=63 has unchanged bilinear
            # alpha but the negative lobe at x=64 touches missing colour.
            expected[:, :W//2-(name == 'lobe')] = False
        require(np.array_equal(candidate, expected), name+' history veto')
        if name == 'lobe':
            require(np.all(control[:, 63] == 0.), 'negative lobe control')
        if not covered and name != 'reset':
            require(np.all(control == 0.), name+' camera-only control')
        h = self.histories[1]
        value = self.texture(h['tex'][h['idx']])
        current = self.texture(h['cur'])
        require(np.array_equal(value[expected], current[expected]), name+' stale history')
        result = dict(rejected=int(expected.sum()), camera_only_rejected=int((control == 1.).sum()),
                      changed_rgb=int((a[:, :, :3] != b[:, :, :3]).sum()))
        # A dropped correspondence must not disable later valid histories.
        # Duplicated and overflowing slots also poison their own witness.
        clean = self.scene('still', 0, 'replacement' if name == 'replacement' else '')
        self.render(clean, 0., 10)
        if name in ('overflow', 'duplicate'):
            require(np.all(self.rejection(1) == 1.), name+' invalid previous witness')
            self.render(clean, 0., 11)
        require(np.all(self.rejection(1) == 0.), name+' did not recover')
        return result

    def disagreement(self, amount):
        # The middle pane contributes colour while almost never winning
        # stochastic depth. Collect its actual displacement regardless.
        layers = self.scene('middle', amount)
        z, _, rgb, seed, glow, geo = layers[1]
        layers[1] = (z, .001, rgb, seed, glow, geo)
        self.begin()
        old = self.scene('still', 0)
        old[1] = (z, .001, rgb, seed, glow, old[1][-1])
        self.render(old, 0., 1)
        self.render(layers, 0., 2)
        motion = self.texture(self.motion)[4:-4, 8:-8]
        require(np.all(motion[:, :, 2] == amount), 'lost faint middle pane')
        candidate = self.rejection(1)[4:-4, 8:-8]
        camera = self.rejection(0)[4:-4, 8:-8]
        # One-layer pixels with zero grain already reject all history.
        eligible = camera == 0.
        target = np.clip((amount-.25)/.5, 0., 1.)
        require(eligible.any() and np.all(candidate[eligible] == target), 'partial disagreement')
        # Read the actual stochastic winning lanes after both resolves.
        g = self.g
        g['bindfbo'](g['FB'], self.output)
        g['disable'](g['DEPTH_TEST'])
        g['disable'](g['BLEND'])  # composite left additive glow blending active
        g['use'](self.wins)
        g['bind_unit'](5, g['TEXMS'], g['targets'][8][3])
        g['draw'](4, 0, 3)
        g['enable'](g['DEPTH_TEST'])
        wins = self.texture(self.motion)[4:-4, 8:-8, 0]
        require(g['geterror']() == 0 and np.any(wins[eligible]) and np.any(wins[eligible] == 0),
                'missing winning or losing middle-pane control')
        return dict(relative_px=amount, eligible=int(eligible.sum()), rejected_weight=float(target),
                    no_middle_winner=int((wins[eligible] == 0).sum()))


def evaluate():
    trial = Trial()
    comparisons = {name: trial.compare(name)
                   for name in ('rigid', 'rigged', 'camera', 'subpixel', 'mixed', 'middle')}
    for kind in ('rigid', 'rigged', 'mixed'):
        row = comparisons[kind]
        require(row['candidate']['rmse'] < .5*row['control']['rmse'], kind+' trailing')
    transitions = {name: trial.transition(name) for name in
                   ('occluded', 'lobe', 'replacement', 'wrong_depth', 'behind',
                    'nan', 'overflow', 'duplicate', 'reset')}
    disagreement = [trial.disagreement(v) for v in (.25, .375, .75)]
    print('Transitions', transitions, 'disagreement', disagreement)
    return dict(spdx='GPL-3.0-or-later', gl=trial.g['get_string'](0x1F02).decode(),
                shader_sha256=hashlib.sha256(SLANG.read_bytes()).hexdigest(),
                observed_size=[W, H], still_frames=STILL, moving_frames=MOVING,
                scope='T3 full panes against sorted 8 sample RGBA32F. '
                      'Linear RGB error over a screen-fixed 80 x 24 interior in the moving sequence. '
                      'Step is the change in error. Contrast gain is projection onto the centred reference. '
                      'Mean rejection reports camera-only control then candidate.',
                comparisons=comparisons, transitions=transitions, faint_middle=disagreement)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    result = evaluate()
    if args.record:
        (HERE.parent/'evidence/surface-motion.json').write_bytes(
            (json.dumps(result, indent=2, allow_nan=False)+'\n').encode('ascii'))
