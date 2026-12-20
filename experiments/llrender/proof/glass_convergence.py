# SPDX-License-Identifier: GPL-3.0-or-later
"""GPU controls for grain inside stationary glass. No simulator, camera motion or clouds."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from unittest.mock import patch

import numpy as np

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
TEST = ROOT/'scripts/perf/test_alpha_stochastic.py'
BEFORE = '47d7ef22994^'
COMPOSITE = 'indra/newview/app_settings/shaders/class1/deferred/alphaStochasticCompositeF.glsl'
FRAMES = 96


def render(ns, layers, temporal, *, freeze=False, reset=False):
    history = ns['new_temporal']() if temporal else None
    samples = []
    for frame in range(1, FRAMES+1):
        ns['TEMPORAL_FRAME'][0] = 1 if freeze else frame
        if reset:
            history['valid'] = False
        ns['stochastic'](layers, 8, 8, scene_rgba=(.5, .5, .5, 0.), temporal=history, readback=False)
        pixels = np.empty((ns['H'], ns['W'], 4), dtype=np.float32)
        ns['readbuffer'](ns['COLOR0'])
        ns['readpixels'](0, 0, ns['W'], ns['H'], ns['RGBA'], ns['FLOAT'], pixels.ctypes.data)
        rgb = pixels[3:-3, 3:-3, :3].astype(np.float64)
        samples.append(rgb)
    data = np.stack(samples)
    if not np.isfinite(data).all():
        raise ValueError('non-finite sample')
    return data


def metrics(frames, reference):
    last = frames[-32:]
    diff = np.diff(last, axis=0)
    def rms(x):
        return float(np.mean(x*x)**.5)
    return dict(first_rmse=rms(frames[0]-reference),
                final_32_rmse=rms(last-reference),
                final_32_temporal_rms=rms(last-last.mean(axis=0)),
                final_32_step_rms=rms(diff), step_p99=float(np.percentile(np.abs(diff), 99)),
                final_32_mean_rgb=last.mean(axis=(0, 1, 2)).tolist())


def evaluate():
    source = TEST.read_text(encoding='utf-8')
    blocks = re.findall(r'# <<bench-shared:begin>>\n(.*?)# <<bench-shared:end>>\n', source, re.S)
    if len(blocks) != 3:
        raise ValueError('shared harness changed')
    baseline = subprocess.check_output(['git', 'rev-parse', BEFORE], cwd=ROOT, text=True).strip()
    old = subprocess.check_output(['git', 'show', baseline+':'+COMPOSITE], cwd=ROOT).decode()
    ns = {'__file__': str(TEST), '__name__': 'glass_controls'}
    with patch.dict(os.environ, STOCH_TEST_SIZE='64x32', STOCH_OLD_REF='1f38b56b50',
                    STOCH_REF_REF='c121dc100c'), patch.object(sys, 'argv', [str(TEST)]):
        exec(compile('\n'.join(blocks[:2]), 'stochastic-shared', 'exec'), ns)
    ns['set_opaque'](1.)
    # Replace only the composite program. All inputs, frame phases, geometry,
    # accumulated colour, temporal resolve and scene attachment stay identical.
    previous = ns['program']([(0x8B31, ns['screen_vertex']),
                              (0x8B30, '#version 420\n'+old.replace('/*[EXTRA_CODE_HERE]*/', '')),
                              (0x8B30, ns['viewer']('stochasticResolveUtilF.glsl'))])
    current = ns['composite']
    results = {}
    scenes = dict(single=[(.3, (.6, .7, .8))], same=[(.3, (.6, .7, .8))]*3,
                  pair=[(.3, (.6, .7, .8)), (.45, (.18, .21, .24))],
                  triple=[(.3, (.6, .7, .8)), (.45, (.18, .21, .24)), (.6, (.8, .7, .6))],
                  contrast=[(.2, (1., 0., 0.)), (.4, (0., 1., 0.)), (.5, (0., 0., 1.))])
    for key, scene in scenes.items():
        layers = [ns['L'](.3+i*.15, a, rgb, seed=5+i) for i, (a, rgb) in enumerate(scene)]
        reference = np.full(3, .5)
        for a, rgb in reversed(scene):
            reference = np.asarray(rgb)*a + reference*(1.-a)
        ns['composite'] = current
        now = render(ns, layers, True)
        raw = render(ns, layers, False)
        fixed = render(ns, layers, True, freeze=True)
        no_history = render(ns, layers, True, reset=True)
        ns['composite'] = previous
        prior = render(ns, layers, True)
        results[key] = dict(layers=scene, analytical=reference.tolist(), temporal=metrics(now, reference),
                            single_frame=metrics(raw, reference), prior=metrics(prior, reference),
                            fixed_phase=metrics(fixed, reference), reset_history=metrics(no_history, reference),
                            changed_rgb=int((now != prior).sum()),
                            max_delta=float(np.abs(now-prior).max()))
        print(key, results[key]['temporal']['final_32_step_rms'], results[key]['changed_rgb'])
    if results['single']['temporal']['final_32_step_rms'] != 0:
        raise AssertionError('single-layer control unexpectedly varied')
    if not results['contrast']['single_frame']['final_32_step_rms'] > 0:
        raise AssertionError('no phase variation in positive control')
    return dict(spdx='GPL-3.0-or-later', frames=FRAMES, size=[64, 32], border=3,
                scope='Flat layers over constant 0.5 linear background. Per-channel linear errors. '
                      'Eight samples, fixed camera and geometry. Prior swaps only the composite. '
                      'Fixed phase repeats frame 1. Reset history forces invalid history on every display. '
                      'Does not simulate transparency classification, a real glass material or video compression.',
                prior=baseline, current_composite_sha256=hashlib.sha256((ROOT/COMPOSITE).read_bytes()).hexdigest(),
                gl=ns['get_string'](0x1F02).decode(), results=results)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record', action='store_true')
    record = parser.parse_args().record
    report = evaluate()
    if record:
        (HERE.parent/'evidence/glass-convergence.json').write_bytes(
            (json.dumps(report, indent=2, allow_nan=False)+'\n').encode('ascii'))
