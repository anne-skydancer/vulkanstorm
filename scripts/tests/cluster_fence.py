# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise viewer cluster routing, roughness and ring lifetime on WGL or Linux SDL2."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import sys


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
VIEWER = REPO/'indra/newview'
TEMP = REPO/'.fixture-tmp'


def extract(work):
    # The viewer implementation, its ABI, both shader programs and the
    # handoff to direct lighting all come from the same checkout.
    for source in ('llslangcluster.h', 'llslangcluster.cpp', 'llslangbindings.h'):
        shutil.copyfile(VIEWER/source, work/source)
    for name in ('llviewerprecompiledheaders', 'llgl', 'llcamera', 'lldir', 'llglslshader',
                 'llrender', 'llrendertarget', 'llvertexbuffer'):
        file = work/(name+'.h')
        file.parent.mkdir(exist_ok=True)
        file.touch()
    for name in ('llgeometryplatform.h', 'llgl46entry.h'):
        shutil.copyfile(REPO/'indra/llrender'/name, work/name)
    code = (VIEWER/'llslangcluster.cpp').read_text(encoding='utf-8')
    # Adapt Windows global proc names to the proof's context-local dispatch.
    functions = set(re.findall(r'\bgl([A-Z]\w+)\(',code))
    functions -= {'GetIntegerv','DrawArrays','GetNamedBufferParameteri64v'}
    context = (HERE / 'vertex_upload.cpp').read_text(encoding='utf-8')
    end = '} // namespace render::gl46'
    context = context[:context.index(end)+len(end)]
    for fn in sorted(functions | {'BindTextureUnit', 'TextureSubImage2D'}):
        if 'LOAD(' + fn + ')' not in context:
            field = '    PFNGL' + fn.upper() + 'PROC ' + fn + ' = nullptr;'
            context = context.replace('public:\n', 'public:\n' + field + '\n', 1)
            context = context.replace('        LOAD(AttachShader);', '        LOAD(' + fn + ');\n        LOAD(AttachShader);', 1)
    (work / 'context_win32.h').write_text(context, encoding='utf-8')
    (work/'dispatch.inc').write_text(''.join(f'#define gl{f} api->{f}\n' for f in sorted(functions)),
                                     encoding='utf-8')
    if sys.platform.startswith('linux'):
        fixture = (HERE / 'cluster_fence.cpp').read_text(encoding='utf-8')
        extra = set(re.findall(r'(?:api->|\bgl\.)([A-Z]\w+)', fixture))
        (work/'sdl_dispatch.inc').write_text(''.join(
            f'    decltype(&gl{f}) {f} = &gl{f};\n' for f in sorted(functions | extra)), encoding='utf-8')
    # Use the direct path's BRDF independently of the cluster's G-buffer decoder.
    util = (VIEWER/'app_settings/shaders/class1/deferred/deferredUtil.glsl').read_text(encoding='utf-8')
    brdf = util[util.index('struct PBRInfo'):util.index('vec3 pbrCalcPointLightOrSpotLight')]
    (work/'direct.frag').write_text("""#version 460
#define M_PI 3.14159265
layout(binding=0) uniform sampler2D orm;
layout(binding=1) uniform sampler2D packedNormal;
layout(location=0) out vec4 result;
""" + brdf + """
void main()
{
    vec2 enc = texelFetch(packedNormal, ivec2(0), 0).xy * 4.0 - 2.0;
    float f = dot(enc, enc);
    vec3 n = normalize(vec3(enc * sqrt(1.0 - f * 0.25), 1.0 - f * 0.5));
    vec3 axis = vec3(0, 0, 1);
    float nl;
    vec3 d, s;
    pbrPunctual(vec3(0), vec3(1), texelFetch(orm, ivec2(0), 0).g, 1.0, n, axis, axis, nl, d, s);
    result = vec4(3.25 * 2.0 * 0.995 * 0.995 * clamp(nl * (d + s), 0.0, 10.0), 0);
}
""", encoding='utf-8')
    source = (VIEWER/'pipeline.cpp').read_text(encoding='utf-8-sig')
    notice = source[:source.index('*/')+2]+'\n'
    def section(start, end):
        i = source.index(start)
        return notice + source[i:source.index(end,i)]
    for name, anchor in (('begin', 'bool use_clustered_point_lights ='),
                         ('route', 'if (use_clustered_point_lights &&'),
                         ('submit', 'if (!clustered_point_lights.empty())')):
        (work / (name + '.inc')).write_text(section(anchor, '#endif'), encoding='utf-8')


def main():
    TEMP.mkdir(parents=True,exist_ok=True)
    env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
    inc = Path(env.get('RENDER_GL_INCLUDE', REPO/'build-vc180-64/packages/include')).resolve()
    with tempfile.TemporaryDirectory(dir=TEMP,prefix='cluster-') as name:
        work = Path(name)
        extract(work)
        exe = work/'cluster.exe'
        compiler = os.environ.get('CXX') or shutil.which('cl.exe') or 'g++'
        if Path(compiler).stem.lower() in ('cl','clang-cl'):
            flags = ['/nologo','/std:c++17','/W4','/WX','/wd4191','/EHsc','/O2','/I'+name,
                     '/external:I'+str(inc),'/external:W0','/Fe:'+str(exe)]
            libs = ['user32.lib','gdi32.lib','opengl32.lib']
        else:
            flags = ['-std=c++17','-Wall','-Wextra','-Werror','-Wno-cast-function-type','-O2',
                     '-I',name,'-isystem',str(inc),'-o',exe]
            libs = ['-lSDL2','-lGL'] if sys.platform.startswith('linux') else ['-luser32','-lgdi32','-lopengl32']
        subprocess.run([compiler,*flags,HERE/'cluster_fence.cpp',*libs], check=True,cwd=work,env=env)
        shaders = VIEWER/'app_settings/shaders/class1'
        subprocess.run([exe,shaders],check=True,cwd=work,env=env,timeout=60)


if __name__ == '__main__':
    main()
