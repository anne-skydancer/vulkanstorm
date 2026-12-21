# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the viewer's live material paths with the same test shader."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
VIEW = ROOT / 'indra/newview'
TEMP = ROOT / '.fixture-tmp'


def main():
    TEMP.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
    with tempfile.TemporaryDirectory(dir=TEMP, prefix='surface-') as name:
        work = Path(name)
        original = (VIEW / 'llfetchedgltfmaterial.cpp').read_text(encoding='utf-8-sig')
        header = (VIEW / 'llsurfacebindings.h').read_text(encoding='utf-8-sig')
        # The fixture supplies the viewer types and intercepts shader calls.
        start = original.index('void LLFetchedGLTFMaterial::bind(')
        end = original.index('LLViewerFetchedTexture* fetch_texture(', start)
        (work / 'bindings.inc').write_text(
            original[start:end] + header[header.index('namespace llsurface'):], encoding='utf-8')
        exe = work / 'bindings.exe'
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'g++'
        if Path(cc).stem.lower() in ('cl', 'clang-cl'):
            flags = ['/nologo', '/std:c++17', '/EHsc', '/W4', '/WX', '/O2', '/I' + name, '/Fe:' + str(exe)]
        else:
            flags = ['-std=c++17', '-Wall', '-Wextra', '-Werror', '-O2', '-I', name, '-o', exe]
        subprocess.run([cc, *flags, HERE / 'surface_bindings.cpp'], check=True, cwd=work, env=env)
        subprocess.run([exe], check=True, cwd=work, env=env, timeout=30)


if __name__ == '__main__':
    main()
