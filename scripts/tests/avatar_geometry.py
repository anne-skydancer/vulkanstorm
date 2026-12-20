# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the avatar gate and proxy tests. Pass --packages <build>/packages to exercise the real meshoptimizer."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


TESTS = Path(__file__).resolve().parent
ROOT = TESTS.parents[1]
TEMP = ROOT / '.fixture-tmp'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--packages', type=Path, help='Autobuild package directory for the viewer build')
    args = parser.parse_args()
    cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'g++'
    msvc = Path(cc).stem.lower() in ('cl', 'clang-cl')
    TEMP.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
    with tempfile.TemporaryDirectory(dir=TEMP, prefix='avatar-') as name:
        work = Path(name)

        def run(test, includes=(), libs=()):
            exe = work / (test + '.exe')
            if msvc:
                flags = ['/nologo', '/std:c++20', '/MD', '/EHsc', '/W4', '/WX', '/O2', '/Fe:' + str(exe)]
                flags.extend('/I' + str(d) for d in includes)
            else:
                flags = ['-std=c++20', '-Wall', '-Wextra', '-Werror', '-O2', '-o', exe]
                flags.extend('-I' + str(d) for d in includes)
            subprocess.run([cc, *flags, TESTS / (test + '.cpp'), *libs], check=True, cwd=work, env=env)
            subprocess.run([exe], check=True, cwd=work, env=env, timeout=60)

        run('first_mesh')
        run('proxy_visibility')
        run('proxy_geometry')
        if args.packages:
            pkg = args.packages.resolve()
            lib = pkg / 'lib/release' / ('meshoptimizer.lib' if msvc else 'libmeshoptimizer.a')
            run('proxy_fit', [ROOT / 'indra/llmeshoptimizer', pkg / 'include'], [lib])
        else:
            print('Skipped the meshoptimizer fit test. Pass --packages to include it.')


if __name__ == '__main__':
    main()
