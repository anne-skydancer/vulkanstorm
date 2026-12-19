# SPDX-License-Identifier: GPL-3.0-or-later
"""Exact 8x stochastic draw stream differential and optional GL timestamps."""
from hashlib import sha256
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile

import numpy as np
from transmission_test import build

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
REPO = ROOT.parents[1]
OUT = ROOT / 'evidence/stochastic.json'
SHADER = ROOT / 'shaders/stochastic.slang'
VIEWER = REPO / 'indra/newview'
RESIDENT = VIEWER / 'app_settings/shaders/class1/deferred'
TABLE = RESIDENT / 'stochasticSampleF.glsl'
ALPHA = RESIDENT / 'alphaStochasticF.glsl'
TMP = REPO / '.fixture-tmp/m01'


def programs(work):
    for entry, stage, slots in [('face', 'vert', []), ('colour', 'frag', []),
                                ('mark', 'frag', [0]), ('screen', 'vert', []),
                                ('inspect', 'frag', [1, 2, 3])]:
        src = build(work, SHADER, entry, slots, stage, fullscreen=entry == 'screen')
        if entry == 'mark' and ('gl_PrimitiveID' not in src or 'gl_SampleMask[0]' not in src):
            raise RuntimeError('lost per-triangle coverage')
        (work / (entry+'.glsl')).write_text(src)
    # Test-only direct control. Wrap the resident fragment functions
    # unchanged. Source the two varying uniforms from immutable draw records.
    controls = TABLE.read_text()+'\n'+ALPHA.read_text()
    for name, lane in [('st_seed', 'x'), ('st_frame', 'y')]:
        old = 'uniform int '+name+';'
        if controls.count(old) != 1:
            raise RuntimeError('resident identity interface changed')
        controls = controls.replace(old, '#define '+name+' int(identity.'+lane+')\n')
    program = """#version 460
layout(location=0) flat in vec4 rgba;
layout(location=1) flat in uvec2 identity;
"""+controls+"""
void main() { gl_SampleMask[0]=alpha_stochastic_mask(rgba.a); }
"""
    (work / 'resident.glsl').write_text(program)
    subprocess.run(['glslangValidator', '-S', 'frag', 'resident.glsl'], cwd=work, check=True)


def comparison(sample):
    a, b, count, peak_a, peak_b = sample.split()
    return dict(colour_sample_differences=int(count), accumulation=int(a), transmission=int(b),
                accumulation_max_abs=float(peak_a), transmission_max_abs=float(peak_b))


def timing(samples):
    rows = np.array([s.split() for s in samples], dtype=float)
    results = {}
    for i, method in enumerate(['direct', 'mdi', 'mdi_occlusion']):
        row = rows[rows[:, 0] == i, 1:]
        if row.shape != (48, 2) or not np.isfinite(row).all() or np.min(row) <= 0:
            raise RuntimeError('invalid timer samples')
        results[method] = {k: dict(zip(('p50', 'p95'), np.percentile(row[:, col], [50, 95]).round(6).tolist()))
                           for col, k in enumerate(('cpu_submit_ms', 'gpu_ms'))}
    return results


def run(time):
    TMP.mkdir(parents=True, exist_ok=True)
    for var in ['TEMP', 'TMP', 'TMPDIR']:
        os.environ[var] = str(TMP)
    with tempfile.TemporaryDirectory(dir=TMP, prefix='stochastic-') as name:
        work = Path(name)
        programs(work)
        exe = work / 'stochastic.exe'
        subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror', '-O2',
                        '-Wno-cast-function-type', HERE/'stochastic.cpp',
                        '-lopengl32', '-lgdi32', '-luser32', '-o', exe], cwd=work, check=True)
        args = [exe, '--time'] if time else [exe]
        device, gl, data, *samples = subprocess.check_output(
            args, text=True, timeout=90, cwd=work).splitlines()
        evidence = json.loads(data)
        evidence['readback_sha256'] = sha256((work/'reference.bin').read_bytes()).hexdigest()
        lanes = evidence['width'] * evidence['height'] * evidence['samples']
        groups = evidence['cases'] * lanes

        def image(name):
            arr = np.fromfile(work/name, dtype='<f4').reshape(evidence['cases'], 2, lanes, 4)
            if not np.isfinite(arr).all():
                raise RuntimeError('invalid stochastic readback')
            return arr

        fp32, fp16 = image('reference.bin'), image('partition.bin')
        if not np.array_equal(fp32[:, 1, :, 2], fp16[:, 1, :, 2]):
            raise RuntimeError('depth changed across colour formats')
        delta = np.abs(fp32-fp16)
        evidence['fp16_partition'] = dict(
            readback_sha256=sha256((work/'partition.bin').read_bytes()).hexdigest(),
            reference_masks=['0x0f', '0xf0'], tested_masks=['0x55', '0xaa'],
            full_depth_passes=1, blended_passes=4, sample_comparisons=groups*4, mismatches=0,
            fp32_partition_vs_standard_comparisons=groups*2,
            cross_precision_depth_comparisons=groups, cross_precision_depth_mismatches=0,
            fp32_vs_fp16_max_abs=dict(accumulation=float(delta[:, 0].max()),
                                     transmission=float(delta[:, 1, :, :2].max())),
            draw_calls_direct=5*evidence['timed_faces'],
            draw_calls_mdi=5*(evidence['draw_calls_mdi']//3),
            draw_calls_culled=5*(evidence['draw_calls_culled']//3))
        lines = iter(samples)
        if time:
            standard = timing([next(lines) for _ in range(48*3)])
        diagnostic = {method: comparison(next(lines))
                      for method in ('resident_repeat', 'direct', 'mdi', 'mdi_occlusion')}
        if time:
            partition = timing([next(lines) for _ in range(48*3)])
        probes = {fmt: {stage: comparison(next(lines))
                        for stage in ('standard', 'transmission_only', 'accumulation_only',
                                      'unblended', 'full_sample_shading')}
                  for fmt in ('rgba16f_rg16f', 'rgba16f_rg32f', 'rgba32f_rg16f', 'rgba32f_rg32f')}
        if list(lines):
            raise RuntimeError('unexpected stochastic output')
    files = [Path(__file__).resolve(), HERE/'stochastic.cpp', HERE/'transmission_test.py',
             SHADER, ROOT/'shaders/coverage.slang', HERE/'alpha_fixture.h', ROOT/'core/stochastic.h',
             ROOT/'core/alpha_visibility.h', ROOT/'gl46/context_win32.h', ROOT/'gl46/api.h',
             VIEWER/'llstochasticstate.h', VIEWER/'llstochasticbluenoise.h', TABLE, ALPHA]
    hashes = {p.relative_to(REPO).as_posix(): sha256(p.read_bytes().replace(b'\r\n', b'\n')).hexdigest()
              for p in files}
    evidence.update(spdx='GPL-3.0-or-later', device=device, gl=gl, source_sha256_lf=hashes,
                    fp16_diagnostic=dict(methods=diagnostic, depth_differences=0, samples_per_method=groups),
                    isolation=dict(repeated_read_comparisons=lanes*4*5*8, repeated_read_mismatches=0,
                                   redraw_samples_per_test=lanes*8, redraws=8, depth_differences=0,
                                   redraw_diagnostics=probes),
                    scope='Strict differential uses synthetic flat materials, 8x RGBA32F + RG32F + D24. '
                          'Resident mask helpers and table as direct control. '
                          'Partitioned FP16 is strict against an independent mask grouping. '
                          'Unpartitioned FP16 is diagnostic with strict depth and repeat reads. '
                          'No viewer timing, temporal composite, glow, depth spread or skinning.')
    if time:
        evidence['timing'] = dict(fp32_standard=standard, fp16_partition=partition,
                                  repetitions=48, warmups=6,
                                  scope='Identical shaders and geometry. Includes face upload, plan '
                                        'and indirect upload when used, clears and three stages '
                                        '(3 FP32 or 5 partitioned FP16 geometry passes). '
                                        'Excludes scene and bound creation, readback and query collection.')
    return evidence


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument('--record', action='store_true')
    modes.add_argument('--verify', action='store_true')
    args = parser.parse_args()
    evidence = run(args.record)
    if args.record:
        # Keep the original three-pass half-float diagnostic and its
        # independent source fingerprints. Its timings are historical.
        if OUT.exists():
            old = json.loads(OUT.read_bytes())
            if 'initial_capture' in old or 'fp16_partition' not in old:
                evidence['initial_capture'] = old.get('initial_capture', old)
        OUT.write_text(json.dumps(evidence, indent=2, allow_nan=False)+'\n', encoding='utf-8', newline='\n')
    if args.verify:
        recorded = json.loads(OUT.read_bytes())
        def deterministic(data):
            data = {k: v for k, v in data.items() if k not in ('fp16_diagnostic', 'timing', 'initial_capture')}
            data['isolation'] = {k: v for k, v in data['isolation'].items() if k != 'redraw_diagnostics'}
            return data
        if deterministic(evidence) != deterministic(recorded):
            raise SystemExit('stochastic evidence differs')
    print('Exact FP32 control and partitioned FP16:', evidence['sample_comparisons'],
          evidence['fp16_partition']['sample_comparisons'], 'sample comparisons')
    print('Unpartitioned FP16 diagnostics:', evidence['fp16_diagnostic']['methods'])
    if args.record:
        print(evidence['timing'])
