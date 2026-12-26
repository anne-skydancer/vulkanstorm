# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile mesh intake, delivery and the wearer's first-appearance gate against stand-ins."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
VIEWER = REPO / 'indra' / 'newview'


def extract(work):
    source = (VIEWER / 'llmeshrepository.cpp').read_text(encoding='utf-8-sig')
    header = (VIEWER / 'llmeshrepository.h').read_text(encoding='utf-8-sig')
    avatar = (VIEWER / 'llvoavatar.cpp').read_text(encoding='utf-8-sig')

    def section(text, first, after):
        begin = text.index(first)
        return text[begin:text.index(after, begin)] + '\n'

    license_text = source[:source.index('*/') + 2] + '\n'
    (work / 'requests.inc').write_text(license_text + section(
        header, 'class RequestStats\n', 'class MeshLoadData;'
    ), encoding='utf-8')
    (work / 'results.inc').write_text(license_text + section(
        header, '    class LODRequest : public RequestStats\n', '    //set of requested skin info'
    ), encoding='utf-8')
    (work / 'delivery.inc').write_text(license_text + section(
        header, '    struct Delivery\n', '    //list of mesh ids awaiting skin info'
    ), encoding='utf-8')
    (work / 'intake.inc').write_text(license_text + section(
        source, 'void LLMeshRepoThread::notifyLoadedMeshes()', 'S32 LLMeshRepoThread::getActualMeshLOD('
    ) + section(
        source, 'void LLMeshRepository::notifySkinInfoReceived(', 'void LLMeshRepository::notifyDecompositionReceived('
    ) + section(
        source, 'void LLMeshRepository::notifyMeshLoaded(', 'S32 LLMeshRepository::getActualMeshLOD('
    ), encoding='utf-8')
    gate = avatar[avatar.index('bool LLVOAvatar::hasPendingAttachedMeshes()'):]
    (work / 'wearer.inc').write_text(avatar[:avatar.index('*/') + 2] + '\n' + section(
        gate, '        const int resident =', '\n    };'
    ), encoding='utf-8')


def main():
    scratch = Path(os.environ.get('TMPDIR') or REPO / '.fixture-tmp')
    scratch.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(scratch), TMP=str(scratch), TMPDIR=str(scratch))
    with tempfile.TemporaryDirectory(dir=scratch, prefix='mesh-delivery-') as name:
        work = Path(name)
        extract(work)
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'c++'
        for test in ('mesh_delivery', 'first_mesh'):
            exe = work / (test + '.exe')
            if Path(cc).stem.lower() in ('cl', 'clang-cl'):
                flags = ['/nologo', '/std:c++17', '/O2', '/EHsc', '/W4', '/WX',
                         '/I' + name, '/I' + str(VIEWER), '/Fe:' + str(exe)]
            else:
                flags = ['-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror',
                         '-I', name, '-I', VIEWER, '-o', exe]
            subprocess.run([cc, *flags, HERE / (test + '.cpp')], check=True, cwd=work, env=env)
            subprocess.run([exe], check=True, cwd=work, env=env, timeout=30)


if __name__ == '__main__':
    main()
