# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a private GL 4.6 surface and exercise the real page allocator and avatar pass."""
from pathlib import Path
import tempfile
import os
import re
import subprocess
import shutil
import sys

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
NEWVIEW = REPO / 'indra/newview'


def lamp_programs(root):
    source = (NEWVIEW / 'llvieweroctree.cpp').read_text(encoding='utf-8')
    table = source.split('static U16 sOcclusionIndices[] =')[1].split('};')[0]
    fan = [int(x, 2) for x in re.findall(r'b([01]{3})', table)]
    assert len(fan) == 64
    (root / 'fans.inl').write_text(','.join(map(str, fan)), encoding='utf-8')
    shader = NEWVIEW / 'app_settings/shaders'
    for folder, names in (
        ('class1/environment', ['srgbF']),
        ('class1/deferred', ['deferredUtil', 'proxyLampF', 'packetLampF', 'lampContactF', 'tintPBRF']),
        ('class3/deferred', ['proxyPointV', 'proxyPointF', 'pointLightV', 'multiPointLightV', 'spotLightF',
                             'packetLightV', 'packetPointF', 'packetSpotF']),
    ):
        for name in names:
            shutil.copyfile(shader / folder / (name + '.glsl'), root / name)


def main():
    scratch = REPO / '.fixture-tmp'
    scratch.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(scratch), TMP=str(scratch), TMPDIR=str(scratch))
    with tempfile.TemporaryDirectory(dir=scratch) as path:
        root = Path(path)
        lamp_programs(root)
        shutil.copyfile(REPO / 'indra/llrender/lllampclip.h', root / 'lllampclip.h')
        for header in ('llgeometryplatform.h', 'llgl46entry.h', 'lllamplens.inl'):
            shutil.copyfile(REPO / 'indra/llrender' / header, root / header)
        for layout in ('Solid', 'Mask', 'PBR', 'Tree'):
            name = 'local' + layout + '.glsl'
            shutil.copyfile(NEWVIEW / 'app_settings/shaders/class1/slang/lamp' / name, root / name)
        # Reuse the production geometry fixture's complete offscreen context.
        source = (HERE / 'vertex_upload.cpp').read_text(encoding='utf-8')
        end = '} // namespace render::gl46'
        (root / 'context_win32.h').write_text(source[:source.index(end)+len(end)], encoding='utf-8')
        for file, dependency in [('llproxypass.h', 'llproxygeometry.h'), ('lllampbatch.h', 'v3math.h'),
                                 ('llpointshadowcache.h', 'llimagegl.h')]:
            source = (NEWVIEW / file).read_text(encoding='utf-8')
            include = f'#include "{dependency}"'
            assert source.count(include) == 1
            (root / file).write_text(source.replace(include, ''), encoding='utf-8')
        exe = root / 'lamp.exe'
        cc = os.environ.get('CXX') or shutil.which('g++') or 'cl'
        if sys.platform.startswith('linux'):
            args = ['-std=c++20','-O2','-Wall','-Wextra','-Werror',
                    '-I'+str(root),'-I'+str(NEWVIEW),'-o',str(exe)]
            libs = ['-lSDL2','-lGL']
        elif Path(cc).stem.lower() == 'cl':
            args = ['/nologo','/std:c++20','/EHsc','/O2','/I'+str(root),'/I'+str(NEWVIEW),'/Fe:'+str(exe)]
            libs = ['opengl32.lib','gdi32.lib','user32.lib']
        else:
            args = ['-std=c++20','-O2','-Wall','-Wextra','-Werror','-Wno-cast-function-type',
                    '-I'+str(root),'-I'+str(NEWVIEW),'-o',str(exe)]
            libs = ['-lopengl32','-lgdi32','-luser32']
        subprocess.run([cc,*args,str(HERE/'point_shadow_gl.cpp'),*libs],cwd=root,env=env,check=True)
        subprocess.run([str(exe)],cwd=root,env=env,check=True,timeout=150)


if __name__ == '__main__':
    main()
