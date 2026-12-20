# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the viewer's material publication and completion paths with small face and fetch fixtures."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


TESTS = Path(__file__).resolve().parent
ROOT = TESTS.parents[1]
TEMP = ROOT / '.fixture-tmp'


def function(text, signature, prefix=''):
    # Functions are defined at top level. Use the indentation of the
    # closing brace to skip nested callbacks and conditionals.
    start = text.index('\n' + prefix + signature) + 1
    end = text.index('\n' + prefix + '}', start)
    return text[start:end] + '\n' + prefix + '}'


def extract(folder):
    def read(name):
        return (ROOT / 'indra' / name).read_text(encoding='utf-8-sig')

    te = read('llprimitive/lltextureentry.h')
    getter = read('llprimitive/lltextureentry.cpp')
    viewer = read('newview/llviewerobject.cpp')
    asset = read('newview/llfetchedgltfmaterial.cpp')
    shadows = read('newview/llprojectorshadows.cpp')
    ready = function(te, 'bool isGLTFRenderMaterialReady()', '    ')
    (folder / 'ready.inc').write_text(ready, encoding='utf-8')
    parts = [
        function(getter, 'LLGLTFMaterial* LLTextureEntry::getGLTFRenderMaterial('),
        function(asset, 'LLFetchedGLTFMaterial::LLFetchedGLTFMaterial(const LLFetchedGLTFMaterial&'),
        function(asset, 'void LLFetchedGLTFMaterial::materialBegin('),
        function(asset, 'void LLFetchedGLTFMaterial::onMaterialComplete('),
        function(asset, 'void LLFetchedGLTFMaterial::materialComplete('),
        function(viewer, 'S32 LLViewerObject::initRenderMaterial('),
        function(viewer, 'static void prepareFaceMaterial('),
        function(viewer, 'static void detachFaceMaterial('),
        function(shadows, 'bool volume_casts(', '    '),
    ]
    # Execute just the glTF branch before actual texture fetching. Both the
    # legacy normal/specular maps and image fetches require a running viewer.
    update = function(viewer, 'void LLViewerObject::updateTEMaterialTextures(')
    parts.append('void LLViewerObject::updateTEMaterialTextures(U8 te)\n{\n' +
                 update[update.index('    LLTextureEntry* face'):update.index('    auto fetch_texture')] +
                 '    last = mat;\n}')
    (folder / 'material.inc').write_text('\n\n'.join(parts), encoding='utf-8')


def main():
    TEMP.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
    with tempfile.TemporaryDirectory(dir=TEMP, prefix='face-material-') as name:
        work = Path(name)
        extract(work)
        exe = work / 'material.exe'
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'g++'
        if Path(cc).stem.lower() in ('cl', 'clang-cl'):
            args = ['/nologo', '/std:c++17', '/EHsc', '/W4', '/WX', '/O2', '/I' + name, '/Fe:' + str(exe)]
        else:
            args = ['-std=c++17', '-Wall', '-Wextra', '-Werror', '-O2', '-I', name, '-o', exe]
        subprocess.run([cc, *args, TESTS / 'material_readiness.cpp'], check=True, cwd=work, env=env)
        subprocess.run([exe], check=True, cwd=work, env=env, timeout=30)


if __name__ == '__main__':
    main()
