# SPDX-License-Identifier: GPL-3.0-or-later
"""Offscreen stochastic glass controls for texture, sampling, format and motion."""
import argparse
import json
import os
from pathlib import Path
import re
import sys
from unittest.mock import patch

import numpy as np

HERE = Path(__file__).resolve().parent
TEST = HERE.parents[2]/'scripts/perf/test_alpha_stochastic.py'
BG = (.5, .5, .5, 0.)
STILL, MOVING = 96, 32


def harness():
    source = TEST.read_text(encoding='utf-8')
    blocks = re.findall(r'# <<bench-shared:begin>>\n(.*?)# <<bench-shared:end>>\n', source, re.S)
    if len(blocks) != 3:
        raise ValueError('shared stochastic harness changed')
    ns = {'__file__': str(TEST), '__name__': 'glass_texture_controls'}
    with patch.dict(os.environ, STOCH_TEST_SIZE='128x32', STOCH_OLD_REF='1f38b56b50',
                    STOCH_REF_REF='c121dc100c'), patch.object(sys, 'argv', [str(TEST)]):
        exec(compile('\n'.join(blocks), 'stochastic-shared', 'exec'), ns)
    ns.update(layer=ns['pan_layer'], shade=ns['pan_shade'], variant=ns['pan_variant'])
    ns['set_opaque'](1.)
    return ns


def use_float32(ns):
    # Last control only. Keep the eight D24 depth lanes, R8 mask and shaders.
    # Widen accumulation, transmission, measurement, ping-pong and output.
    rgba, rg = ns['RGBA32F'], 0x8230  # GL_RG32F
    accum, trans = ns['texms'](rgba, 8), ns['texms'](rg, 8)
    depth = ns['targets'][8][3]
    target = ns['fbo']((ns['COLOR0'], ns['TEXMS'], accum),
                       (ns['COLOR1'], ns['TEXMS'], trans),
                       (ns['DEPTH_ATT'], ns['TEXMS'], depth))
    ns['targets'][8] = (target, accum, trans, depth)
    output = ns['tex2d'](rgba, ns['RGBA'], ns['FLOAT'])
    ns['scene_fbo'] = ns['fbo']((ns['COLOR0'], ns['TEX2D'], output))
    ns.update(RGBA16F=rgba, RG16F=rg)  # Formats looked up by new_temporal().


def crop(img, dx):
    # Keep the same interior patch of the surface as it moves right.
    return img[4:-4, 8+dx:88+dx, :3].astype(np.float64)


def reference(ns, layers):
    images = []
    for dx in range(MOVING+1):
        ns['PAN'][0] = (dx, 0)
        images.append(crop(ns['sorted_reference'](layers, BG), dx))
    return np.stack(images)


def rms(a):
    return float(np.mean(a*a)**.5)


def metrics(images, ref):
    if not np.isfinite(images).all() or not np.isfinite(ref).all():
        raise ValueError('nonfinite colour')
    error = images-ref
    step = np.diff(error, axis=0)
    # Contrast in phase with each texture, excluding channel offsets.
    pattern = ref-ref.mean(axis=(1, 2), keepdims=True)
    return dict(rmse=rms(error), step_rms=rms(step),
                step_p99=float(np.percentile(np.abs(step), 99)),
                contrast_gain=float(np.mean(images*pattern)/np.mean(pattern*pattern)))


def run(ns, layers, ref, *, samples=8, weight=1/8, freeze=False, reset=False, track=True):
    history = ns['new_temporal']()
    history['weight'] = weight
    pixels = np.empty((ns['H'], ns['W'], 4), dtype=np.float32)
    frames = []
    for frame in range(1, STILL+MOVING+1):
        dx = max(0, frame-STILL)
        ns['TEMPORAL_FRAME'][0] = 1 if freeze else frame
        ns['PAN'][0] = (dx, 0)
        if dx and track:
            history['reproj'] = ns['pan_reproj']((1., 0.))
        if reset:
            history['valid'] = False
        ns['stochastic'](layers, samples, samples, scene_rgba=BG, temporal=history, readback=False)
        if frame > STILL-32:
            ns['readbuffer'](ns['COLOR0'])
            ns['readpixels'](0, 0, ns['W'], ns['H'], ns['RGBA'], ns['FLOAT'], pixels.ctypes.data)
            frames.append(crop(pixels, dx))
    images = np.stack(frames)
    return dict(still=metrics(images[:32], ref[:1]), moving=metrics(images[32:], ref[1:]))


def evaluate():
    ns = harness()
    layers = ns['pan_scene']('T3')
    ref = reference(ns, layers)
    drift = float(np.max(np.abs(ref-ref[:1])))
    if drift > .0001:
        raise AssertionError('reference patch drifted')
    results = {}

    def measure(name, **options):
        row = results[name] = run(ns, layers, ref, **options)
        print(name, *(round(row[phase][key], 7) for phase, key in
                      [('still', 'step_rms'), ('still', 'rmse'),
                       ('moving', 'rmse'), ('moving', 'contrast_gain')]))
        return row

    for denom in (2, 4, 8, 16, 32):
        tracked = measure(f'camera_{denom}', weight=1/denom)
        untracked = measure(f'object_{denom}', weight=1/denom, track=False)
        if tracked['still'] != untracked['still']:
            raise AssertionError('motion controls differ before movement')
    fixed = measure('fixed_phase', freeze=True)
    reset = measure('reset_history', reset=True)
    measure('four_samples', samples=4)
    use_float32(ns)
    measure('float32')
    if not fixed['still']['step_rms'] < results['camera_8']['still']['step_rms'] < reset['still']['step_rms']:
        raise AssertionError('phase variation or temporal control missing')
    return dict(spdx='GPL-3.0-or-later', gl=ns['get_string'](0x1F02).decode(),
                scene='Shared T3 full panes over a constant 0.5 linear background. '
                      'Sorted 8 sample RGBA32F reference with the same texture shader and positions.',
                layers=layers, size=[128, 32], still_frames=STILL, moving_frames=MOVING,
                scope='Last 32 still frames and next 32 translating one pixel right per frame. '
                      'Same 80 by 24 interior in surface coordinates. Linear RGB error against sorted. '
                      'Steps are successive differences of that error. Contrast gain projects the result '
                      'onto the spatially centred reference texture. Ideal gain 1. '
                      'Camera has exact reprojection. Object keeps the camera still. Suffix is '
                      'the reciprocal minimum current-frame weight. Other rows use 1/8 and camera '
                      'reprojection. Fixed phase repeats frame 1. Reset invalidates history each frame. '
                      'Float32 widens all floating-point attachments. D24 and R8 are unchanged.',
                max_sorted_drift=drift, results=results)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    report = evaluate()
    if args.record:
        (HERE.parent/'evidence/glass-texture.json').write_bytes(
            (json.dumps(report, indent=2, allow_nan=False)+'\n').encode('ascii'))
