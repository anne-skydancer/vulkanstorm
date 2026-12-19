# SPDX-License-Identifier: GPL-3.0-or-later
"""M4 immutable texture versions, host checks and native Windows GL 4.6 PBOs."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
CPP = ROOT / 'proof/texture_stream_test.cpp'
TARGET = ROOT / 'evidence/texture-stream.json'
TMP = ROOT.parents[1] / '.fixture-tmp/m01'


def run():
    TMP.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, TMP=str(TMP), TEMP=str(TMP))
    with tempfile.TemporaryDirectory(dir=TMP, prefix='stream-') as name:
        exe = Path(name) / 'texture_stream_test.exe'
        subprocess.run(['g++', '-std=c++20', '-DSTREAM_GL', '-O2', '-Wall', '-Wextra',
                        '-Werror', '-Wno-cast-function-type', CPP, '-lopengl32', '-lgdi32',
                        '-luser32', '-o', exe], cwd=name, check=True, env=env)
        rows = subprocess.check_output([exe], cwd=name, text=True, timeout=30, env=env)
    host, device, gl, status = rows.splitlines()
    if host != 'host ok' or status != 'gl ok':
        raise RuntimeError(rows)
    sources = [Path(__file__).resolve(), CPP, ROOT / 'core/texture_stream.h',
               ROOT / 'core/scene_lists.h', ROOT / 'core/resources.h']
    sources += [ROOT / 'gl46' / (h + '.h') for h in ('api', 'context_win32', 'timeline', 'upload_ring')]
    hashes = {p.relative_to(ROOT).as_posix(): hashlib.sha256(
              p.read_bytes().replace(b'\r\n', b'\n')).hexdigest() for p in sources}
    return dict(spdx='GPL-3.0-or-later', device=device, gl=gl,
                host_checks=['incomplete mip', 'late recipient', 'cancellation before and after submission',
                             'pitch and size overflow', 'thread ownership', 'stale epoch', 'budget',
                             'retained binding', 'last reader', 'eviction'],
                paths=['explicit flush', 'coherent'], ring_slots=3, slot_bytes=72,
                formats=['RGBA8', 'SRGB8_ALPHA8'], extents=[[5, 3], [2, 1], [1, 1]],
                uploads_per_path=4, overlapping_versions_read_per_path=2,
                bytes_compared_per_path=144, mismatches=0, gl_errors=0,
                scope='Synthetic arrival order, raw mip readback. No sampler conversion, viewer '
                      'latency, shared context comparison or texture-heavy teleport.',
                source_sha256_lf=hashes)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--record', action='store_true')
    mode.add_argument('--verify', action='store_true')
    args = parser.parse_args()
    result = run()
    if args.record:
        TARGET.write_text(json.dumps(result, indent=2)+'\n', encoding='utf-8', newline='\n')
    if args.verify and result != json.loads(TARGET.read_bytes()):
        raise SystemExit('Texture stream evidence differs')
    print(result['gl'], 'passed immutable texture checks with both PBO publication modes')
