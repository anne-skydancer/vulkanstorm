# SPDX-License-Identifier: GPL-3.0-or-later
"""Build and run the native point shadow test. Use --gl on Windows to
compare both generated receiver paths. Optional --proof-root and --room
run the original private room replay using the llrender proof checkout.
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--gl', action='store_true')
    parser.add_argument('--proof-root', type=Path, help='llrender-redesign checkout at 4d99fb833b3')
    parser.add_argument('--room', type=Path, help='20261218-183044-room observation directory')
    parser.add_argument('--report', type=Path, help='optional aggregate replay JSON')
    args = parser.parse_args()
    if bool(args.proof_root) != bool(args.room) or (args.report and not args.room):
        parser.error('the room replay needs both --proof-root and --room')
    scratch = (args.proof_root or REPO).resolve() / '.fixture-tmp'
    scratch.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(scratch), TMP=str(scratch), TMPDIR=str(scratch))
    with tempfile.TemporaryDirectory(dir=scratch, prefix='point-pages-') as name:
        work = Path(name)
        exe = work / 'pages.exe'
        cc = os.environ.get('CXX') or shutil.which('g++') or 'cl'
        include = REPO / 'indra/newview'
        if Path(cc).stem.lower() in ('cl', 'clang-cl'):
            flags = ['/nologo', '/std:c++20', '/EHsc', '/O2', '/I'+str(include), '/Fe:'+str(exe)]
        else:
            flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-I', include, '-o', exe]
        subprocess.run([cc, *flags, HERE/'point_shadow_pages.cpp'], cwd=work, env=env, check=True)
        subprocess.run([exe], cwd=work, env=env, check=True)
        if args.gl:
            from point_shadow_receivers import check
            check(exe)
        if args.room:
            import sys
            proof = args.proof_root.resolve()/'experiments/llrender/proof'
            command = [sys.executable, '-B', HERE/'point_shadow_replay.py', exe, proof, args.room.resolve()]
            if args.report:
                command.append(args.report.resolve())
            subprocess.run(command, cwd=work, env=env, check=True)


if __name__ == '__main__':
    main()
