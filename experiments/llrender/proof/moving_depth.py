# SPDX-License-Identifier: GPL-3.0-or-later
"""Native reduced caster depth, shared outputs and four-read receiver."""
import argparse
from hashlib import sha256
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'evidence/moving-depth.json'
TMP = ROOT.parents[1] / '.fixture-tmp/m01'
TEST = ROOT / 'proof/moving_depth_test.cpp'


def run():
    TMP.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, TMP=str(TMP), TEMP=str(TMP), TMPDIR=str(TMP))
    with tempfile.TemporaryDirectory(dir=TMP, prefix='moving-depth-') as name:
        work = Path(name)
        exe = work / 'moving_depth_test.exe'
        subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror', '-O2',
                        '-Wno-cast-function-type', TEST, '-lopengl32', '-lgdi32', '-luser32',
                        '-o', exe], cwd=work, env=env, check=True)
        device, gl, result = subprocess.check_output(
            [exe], text=True, timeout=60, cwd=work, env=env).splitlines()
    half, error = result.split()
    if not (0 < int(half) < 8 and math.isfinite(float(error)) and 0 <= float(error) < 3e-5):
        raise RuntimeError('invalid moving depth receipt')
    shader = ROOT / 'proof/generated/proxy_caster.inl'
    if shader.read_text().count('textureGather(') != 4:
        raise RuntimeError('proxy receiver gather count changed')
    sources = [Path(__file__).resolve(), TEST, shader, ROOT / 'proof/proxy_caster.slang',
               ROOT / 'proof/coverage.slang', ROOT / 'gl46/context_win32.h',
               ROOT / 'gl46/api.h', ROOT / 'gl46/moving_depth.h']
    sources.extend(ROOT / 'core' / (h + '.h') for h in ('world_proxy', 'world_submission',
                   'light_work', 'scene_lists', 'world_draws', 'texture_stream', 'material_family'))
    hashes = {p.relative_to(ROOT).as_posix(): sha256(p.read_bytes().replace(b'\r\n', b'\n')).hexdigest()
              for p in sources}
    return dict(spdx='GPL-3.0-or-later', source_sha256_lf=hashes, device=device, gl=gl,
                consumers=2, unique_jobs=2, lamp_types=['point', 'narrow projector'], slots=2,
                interior=512, guard=16, depth_format='D32F', samples=8,
                slot_format='R32UI', slot_bytes=544*544*6*4, sample_votes_left_half=int(half),
                packed_words_compared=3*2*6*544**2, packed_mismatches=0,
                receiver_reads=4, receiver_depths=[4, 4.03, 6, 9], receiver_values=512**2*4,
                receiver_max_absolute_error=float(error), receiver_error_budget=3e-5,
                controls=['Two views in opposing order, one uploaded reduced mesh with attachments.',
                          'Six asymmetric faces with a partial foreground edge and a second depth.',
                          'Aperture scaling, hostile state, stale pose rejection, repeated upload, '
                          'output slot reversal and clearing one slot without disturbing its neighbor.',
                          'Four gathers at self depth, onset, between layers and behind both layers '
                          'compared to independent sixteen-tap evaluation.'],
                scope='Synthetic geometry. No viewer integration, animation timing, in-world visual '
                      'comparison, ordinary moving surfaces or vendor coverage beyond the recorded device.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--record', action='store_true')
    mode.add_argument('--verify', action='store_true')
    args = parser.parse_args()
    evidence = run()
    if args.record:
        OUT.write_text(json.dumps(evidence, indent=2, allow_nan=False)+'\n', encoding='utf-8', newline='\n')
    if args.verify and evidence != json.loads(OUT.read_bytes()):
        raise SystemExit('Moving depth evidence differs')
    print('PASS moving depth', evidence['packed_words_compared'], 'packed words,',
          evidence['receiver_values'], 'receiver values, max error', evidence['receiver_max_absolute_error'])
