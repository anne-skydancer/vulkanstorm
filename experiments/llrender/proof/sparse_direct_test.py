# SPDX-License-Identifier: GPL-3.0-or-later
"""Build and run the Windows GL 4.6 sparse shadow backing comparison."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
VIEWER = REPO / 'indra/newview'
SHADER = VIEWER / 'app_settings/shaders/class1/deferred/shadowStochasticUtil.glsl'
CPP = HERE / 'sparse_direct_test.cpp'
TARGET = HERE.parent / 'evidence/sparse-direct.json'
BUDDY, INTERIOR, GUARD = 512, 512, 16
PITCH = INTERIOR + 2 * GUARD
SLAB = PITCH * 4
DENSE = BUDDY**2 * 24


def fingerprint():
    sources = (Path(__file__), CPP, SHADER, HERE.parent / 'gl46/context_win32.h',
               HERE.parent / 'gl46/api.h', VIEWER / 'llshadowbacking.h',
               VIEWER / 'llshadowpagetable.h', VIEWER / 'llprojectorshadowpool.h',
               VIEWER / 'llshadowmethod.h')
    return {p.name: hashlib.sha256(p.read_bytes().replace(b'\r\n', b'\n')).hexdigest()
            for p in sources}


def measure():
    tmp = REPO / '.fixture-tmp/m01'
    tmp.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, TMP=str(tmp), TEMP=str(tmp))
    with tempfile.TemporaryDirectory(dir=tmp, prefix='sparse-direct-') as name:
        exe = Path(name) / 'sparse_direct_test.exe'
        subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror',
                        '-Wno-cast-function-type', '-O2', CPP, '-lopengl32', '-lgdi32',
                        '-luser32', '-o', exe], cwd=name, check=True, env=env)
        rows = subprocess.check_output([exe, SHADER], cwd=name, env=env, text=True, timeout=60)
    device, gl, control, direct = rows.splitlines()
    result = dict(spdx='GPL-3.0-or-later', device=device, gl=gl, virtual_side=8192,
                  dense_side=BUDDY, dense_bytes=DENSE, interior=INTERIOR, guard=GUARD,
                  tile=PITCH, slab=SLAB, formats=['D32F', 'RGBA16'], cycles_per_path=2,
                  sampled_functions=['stSpotQuadTile', 'stSampleTransTile'],
                  receiver_depths=[.375, .625], source_sha256_lf=fingerprint())
    for single, label, row in ((False, 'copy_s_to_l', control), (True, 'direct_l', direct)):
        texels, guards, status, writes, copies, peak, dx, dy = map(int, row.split())
        # Two generations, each checked after initial publication, one-face
        # replacement and partial release. Also check one moved buddy tile.
        if (texels != 26 * PITCH**2 + 256**2 or guards != 26 * (PITCH**2 - INTERIOR**2)
                or writes != 14 or copies != (0 if single else writes)
                or peak != DENSE + SLAB**2 * (12 if single else 24)
                or status != 7 * 2 * (BUDDY**2 + SLAB**2) // (dx * dy)):
            raise ValueError(f'Unexpected {label} coverage {row}')
        result[label] = dict(committed_bytes_peak=peak, committed_bytes_after_release=DENSE,
                             slab_bytes=peak-DENSE, slab_writes=writes, slab_copy_pairs=copies,
                             residency_stride=[dx, dy], residency_probe_pairs=status,
                             raw_and_filtered_texels=texels, guard_texels=guards)
    result.update(mismatched_texels=0, dense_repack_survived=True, reused_addresses=True,
                  limits_of_proof='Synthetic scissored opaque and tinted draws. Compares raw D32F '
                  'and RGBA16 plus viewer lookups packed to RGBA8 after depth comparison and tint '
                  'interpolation. Preserves existing single-layer tint semantics. Peak bytes count '
                  'committed shadow payload only. No driver overhead, viewer timings, full filter '
                  'or in-world quality measurement.')
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--record', action='store_true')
    mode.add_argument('--verify', action='store_true')
    args = parser.parse_args()
    evidence = measure()
    if args.record:
        TARGET.write_text(json.dumps(evidence, indent=2, allow_nan=False) + '\n',
                          encoding='utf-8', newline='\n')
    if args.verify and evidence != json.loads(TARGET.read_bytes()):
        raise SystemExit('Sparse direct evidence differs')
    print(evidence['direct_l']['raw_and_filtered_texels'], 'matching raw and filtered texels,',
          evidence['direct_l']['residency_probe_pairs'], 'residency probe pairs per path')
