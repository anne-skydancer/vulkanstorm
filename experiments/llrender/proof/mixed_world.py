# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a GL 4.6 two-view mixed world and compare independent and shared shadows."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np

import mixed_analysis
import mixed_inputs
from transmission_test import build
from vectors import check
import world_suite


HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
OUT = ROOT / 'evidence/mixed-world.json'
STEPS, WARM, SAMPLES = 16, 16, 64
MAPS = ('coherent', 'flush')
SLOTS = dict(mixedVertex=[7,13], fixedVertex=[13,14], fixedMask=[0,13],
             mixedGeometry=[0,1,2,3,13], screenVertex=[], mixedLighting=list(range(13)),
             mixedBlend=[*range(11),13])


def digest(path):
    h = sha256()
    with path.open('rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def programs(tmp):
    # The new module and the protected four-gather receiver have different
    # bindings. Keep the actual filter functions in lockstep across both.
    coverage = (HERE / 'coverage.slang').read_text(encoding='utf-8')
    proxy = (HERE / 'proxy_caster.slang').read_text(encoding='utf-8')
    module = (ROOT / 'shaders/cubic_filter.slang').read_text(encoding='utf-8')
    onset = coverage[coverage.index('public float gentleOnset'):coverage.index('float2 visibility(')]
    taps = proxy[proxy.index('float4 proxyWeights'):proxy.index('float proxyVisibility(')]
    taps = taps.replace('float4 proxyWeights', 'public float4 proxyWeights').replace(
        'float proxyQuad', 'public float proxyQuad')
    check((onset+taps).split() == module[module.index('public float gentleOnset'):].split(),
          'coverage arithmetic changed')
    hashes = {}
    for entry, slots in SLOTS.items():
        stage = 'vert' if entry.endswith('Vertex') else 'frag'
        light = entry in ('mixedLighting', 'mixedBlend')
        src = build(tmp, '../shaders/mixed_world.slang', entry, slots, stage,
                    fullscreen=entry == 'screenVertex',
                    spirv_capability='spvImageGatherExtended' if light else None)
        if light:
            # One fixed and four moving gathers for each of the two lamps.
            check(src.count('textureGather(') == 10, 'unexpected filter reads', entry)
        path = tmp / (entry+'.'+stage)
        path.write_bytes(src.encode())
        hashes[entry] = dict(glsl460=digest(path), spirv15=digest(tmp/'test.spv'))
    return hashes


def metrics(data, shared):
    rows = np.array([list(map(int, row.split())) for row in data], dtype=np.int64)
    n = STEPS+WARM+SAMPLES
    check(rows.shape == (n,11) and np.array_equal(rows[:,0], np.arange(n)), 'incomplete counter trace')
    faces = [7,0,0,0,5,6]+[0]*(n-6) if shared else [14]*n
    draws = [17,0,0,0,15,14]+[0]*(n-6) if shared else [56]*n
    check(np.array_equal(rows[:,1], faces) and np.array_equal(rows[:,2], draws), 'fixed invalidation')
    check(np.all(rows[:,3] == (2 if shared else 4)) and np.all(rows[:,5] == 1), 'pose sharing')
    check(np.all(rows[:,6] == np.where(rows[:,0] == 15, 12, 16)), 'missing camera surfaces')
    check(np.all((rows[:,4] > 0) & (rows[:,4] <= 7) if shared else rows[:,4] == 14), 'moving jobs')
    block = rows[-SAMPLES:]
    check(np.all(block[:,7:10] > 0), 'invalid timers')

    def percentiles(col):
        p50, p95 = np.percentile(col/1e6, [50,95])
        return dict(median=float(p50), p95=float(p95))

    counts = dict(fixed_faces=faces[:STEPS], fixed_draws=draws[:STEPS],
                  moving_faces=rows[:STEPS,4].tolist(), moving_jobs=int(rows[0,3]),
                  pose_uploads=int(rows[0,5]), steady_fixed_draws=int(block[:,2].sum()),
                  steady_moving_faces=int(block[:,4].sum()))
    times = dict(prepare_ms=percentiles(block[:,7]), submit_ms=percentiles(block[:,8]),
                 cpu_ms=percentiles(block[:,7]+block[:,8]), gpu_ms=percentiles(block[:,9]),
                 ring_waits=int(block[:,10].sum()))
    return counts, times


def replay(tmp, exe, folder):
    mesh = tmp / 'mesh.bin'
    sizes = mixed_inputs.generate(mesh, folder)
    timings = {}
    reference = None
    for mapping in MAPS:
        work = {}
        timings[mapping] = {}
        # Reverse process order on the second mapping.
        for mode in (('direct','shared') if mapping == 'coherent' else ('shared','direct')):
            output = subprocess.check_output([exe,mesh,mode,mapping], cwd=tmp, timeout=180, text=True)
            gpu, version, *data = output.splitlines()
            work[mode], timings[mapping][mode] = metrics(data, mode == 'shared')
            if reference is None:
                reference = (gpu,version)
            check(reference == (gpu,version), 'device changed')
        report = mixed_analysis.analyse(tmp/'direct.raw',tmp/'shared.raw')
        final = (tmp/'shared.last').read_bytes()
        check(len(final) == (tmp/'shared.raw').stat().st_size//STEPS and
              final == (tmp/'direct.last').read_bytes(), 'in-flight final frame mismatch')
        check(np.isfinite(np.frombuffer(final, '<f4')).all(), 'non-finite final output')
        with (tmp/'shared.raw').open('rb') as raw:
            raw.seek(11*len(final))
            check(raw.read(len(final)) != final, 'inactive translation')
        outputs = (digest(tmp/'shared.raw'), sha256(final).hexdigest())
        if mapping == 'coherent':
            first = (report,work,outputs)
        else:
            check(first == (report,work,outputs), 'persistent mapping changed work or results')
        print('PASS', 'recorded' if folder else 'public', mapping, report['images_compared'],
              'images, avatar pixels', report['avatar_pixels'], 'median GPU ms',
              {k:v['gpu_ms']['median'] for k,v in timings[mapping].items()}, flush=True)
    evidence = dict(geometry=sizes, device=gpu, gl=version, per_mapping=report, counters=work,
                    final_frame_equal=True, mappings_equal=True, timing=timings)
    if not folder:
        evidence['output_sha256'] = outputs[0]
    return evidence


def run(room):
    files = ('core/mixed_submission.h','core/light_work.h','core/world_history.h','core/world_submission.h',
             'core/world_proxy.h','gl46/api.h','gl46/device.h','gl46/mixed_queue.h','gl46/moving_depth.h',
             'gl46/raster.h','gl46/upload_ring.h','proof/mixed_world.cpp','proof/mixed_world.py',
             'proof/mixed_fixture.h','core/lamp_pool.h',
             'proof/mixed_inputs.py','proof/mixed_analysis.py','proof/mixed_submission_test.cpp',
             'proof/proxy_caster.slang','proof/coverage.slang','proof/generated/proxy_caster.inl',
             'shaders/mixed_world.slang','shaders/cubic_filter.slang','shaders/material_response.slang',
             'shaders/pbr_response.slang','shaders/local_response.slang')
    hashes = {p:sha256((ROOT/p).read_bytes().replace(b'\r\n',b'\n')).hexdigest() for p in files}
    with tempfile.TemporaryDirectory(dir=world_suite.TMP, prefix='mixed-world-') as name:
        tmp = Path(name)
        host = world_suite.compile_and_run('mixed_submission', tmp, [])[0]
        code = programs(tmp)
        exe = tmp / 'mixed_world.exe'
        subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-Wno-cast-function-type',
                        '-O2',HERE/'mixed_world.cpp','-lopengl32','-lgdi32','-luser32','-o',exe],
                       cwd=tmp, check=True)
        result = dict(spdx='GPL-3.0-or-later', source_sha256_lf=hashes, host=host, programs=code,
                      interior=512, guard=16, moving_samples=8, moving_reads=4, target_bytes=50 << 20,
                      views=2, render_size=[256,192], mappings=list(MAPS), warmup=WARM, samples=SAMPLES,
                      public=replay(tmp,exe,None),
                      scope=['Controlled room with one point light and one narrow projector.',
                             'Direct and shared use the same material shaders and reduced geometry.',
                             'Recorded poses use synthetic materials and nonzero opacity treated as solid.',
                             'Timing translates the last pose. No scene import, readback or frame-rate claim.'])
        if room:
            result['recorded'] = replay(tmp,exe,room)
        return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--record', action='store_true')
    mode.add_argument('--verify', action='store_true')
    parser.add_argument('--room',type=Path, help='Optional original six-pose observation directory')
    parser.add_argument('--suite',action='store_true',help='Also run all M4 host and native GL controls')
    args = parser.parse_args()
    if args.record and not args.room:
        parser.error('Recording the complete result needs --room')
    world_suite.TMP.mkdir(parents=True,exist_ok=True)
    os.environ['TMP'] = os.environ['TEMP'] = os.environ['TMPDIR'] = str(world_suite.TMP)
    if args.suite:
        for test in ('world_suite','pbr_family','moving_depth','mixed_seam'):
            extra = ['--gpu'] if test == 'world_suite' else []
            subprocess.run([sys.executable,'-B',HERE/(test+'.py'),'--verify',*extra],
                           cwd=world_suite.REPO,check=True)
    result = run(args.room.resolve(strict=True) if args.room else None)
    if args.record:
        OUT.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    if args.verify:
        expected = json.loads(OUT.read_bytes())
        if not args.room:
            expected.pop('recorded')
        for section in ('public','recorded') if args.room else ('public',):
            for doc in (result,expected):
                doc[section].pop('timing')
        changed = [key for key in result.keys() | expected.keys() if result.get(key) != expected.get(key)]
        check(not changed,'mixed scene evidence differs',changed)


if __name__ == '__main__':
    main()
