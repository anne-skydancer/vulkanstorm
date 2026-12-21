# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a driver-independent test with the viewer's mesh and batch methods."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
SCRATCH = REPO / '.fixture-tmp'


def extract(work):
    def section(source, first, after):
        code = (REPO / 'indra' / source).read_text(encoding='utf-8-sig')
        pos = code.index(first)
        license = code[:code.index('*/') + 2] if code.startswith('/*') else code.splitlines()[0]
        return license + '\n' + code[pos:code.index(after, pos)] + '\n'

    (work / 'tangent.inc').write_text(section(
        'llmath/llvolume.cpp', 'static void normalizeMeshTangent(', 'bool LLVolumeFace::cacheOptimize('
    ), encoding='utf-8')
    source = (REPO / 'indra/newview/llgeometrydraw.h').read_text(encoding='utf-8')
    draw = source[source.index('namespace llgeometry\n'):]
    (work / 'draw.inc').write_text(draw + section(
        'newview/lldrawpool.cpp', 'static bool sameDiffuseInputs(', 'void LLRenderPass::pushBatch('
    ), encoding='utf-8')
    (work / 'sun.inc').write_text(section(
        'newview/lldrawpool.cpp', 'void LLRenderPass::pushSunBatches(', 'void LLRenderPass::pushRiggedBatches('
    ), encoding='utf-8')
    (work / 'sun_scope.inc').write_text(section(
        'newview/pipeline.cpp', 'const U32 cascade = U32(LLViewerCamera::sCurCameraID)',
        'renderGLTFObjects(LLRenderPass::PASS_GLTF_PBR, false, rigged);'
    ), encoding='utf-8')
    (work / 'seed.inc').write_text(section(
        'newview/lldrawpoolalpha.cpp', 'static void setCoverageSeed(', 'static bool sameAlphaBindings('
    ), encoding='utf-8')


def main():
    SCRATCH.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(SCRATCH), TMP=str(SCRATCH), TMPDIR=str(SCRATCH))
    with tempfile.TemporaryDirectory(dir=SCRATCH, prefix='mesh-submit-') as name:
        work = Path(name)
        extract(work)
        exe = work / 'mesh_submission.exe'
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'c++'
        if Path(cc).stem.lower() in ('cl', 'clang-cl'):
            flags = ['/nologo', '/std:c++17', '/O2', '/EHsc', '/W4', '/WX', '/I' + name, '/Fe:' + str(exe)]
        else:
            flags = ['-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror', '-I', name, '-o', exe]
        subprocess.run([cc, *flags, HERE / 'mesh_submission.cpp'], check=True, cwd=work, env=env)
        subprocess.run([exe], check=True, cwd=work, env=env, timeout=30)


if __name__ == '__main__':
    main()
