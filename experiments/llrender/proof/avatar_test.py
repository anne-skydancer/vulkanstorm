# SPDX-License-Identifier: GPL-3.0-or-later
"""Execute the current viewer's scheduler and unmodified stochastic cube filter under WGL."""
from pathlib import Path
import argparse
import hashlib
import os
import re
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
VIEW = REPO / 'indra/newview'


def fixture():
    # The viewer utility is an external subject. Supply a normal-facing planar
    # receiver and no screen-space occluders. Use its actual bias definitions.
    source = VIEW / 'app_settings/shaders/class1/deferred/shadowStochasticUtil.glsl'
    util = source.read_text(encoding='utf-8')
    fit = (VIEW / 'llshadowcascadefit.h').read_text(encoding='utf-8')
    constants = re.findall(r'constexpr float (SHADOW_(?:BIAS|NORMAL_OFFSET|PLANE_BIAS_MAX)_TEXELS) = ([\d.]+)f;', fit)
    if len(constants) != 3:
        raise ValueError('Viewer receiver constants changed')
    defs = [line for line in util.splitlines() if line.startswith(('#define ST_SPOT_', '#define ST_GOLDEN '))]
    defs.extend(f'#define {k} {v}' for k, v in constants)
    ign = util[util.index('float stIGN('):util.index('vec2 stNoise(')]
    cube = util[util.index('// <G1-BEGIN>'):util.index('vec3 sampleProjectorShadowRGB(')]
    frag = '#version 460 core\n' + '\n'.join(defs) + '\n' + ign + """
vec3 shadowReceiverGeometry(vec2 uv, vec3 pos, vec3 norm, vec3 dir, out float s) {
    s = 0.; return norm;
}
""" + cube + """
vec4 getPosition(vec2 uv) { return vec4(0.,0.,-1000.,1.); }
uniform float range_m;
layout(location=0) out vec4 value;
void main() {
    value = vec4(sampleProjectorCubeShadowRGB(vec3(0,0,-range_m), vec3(0,0,1), vec2(.5), 1., false), 1.);
}
"""
    vert = """#version 460 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p*2.-1.,0.,1.);
}
"""
    print('stochastic utility SHA256', hashlib.sha256(source.read_bytes()).hexdigest(), flush=True)
    return vert, frag


def run(compare=False):
    temp = REPO / '.fixture-tmp/m01'
    temp.mkdir(parents=True, exist_ok=True)
    vswhere = Path(os.environ['ProgramFiles(x86)']) / 'Microsoft Visual Studio/Installer/vswhere.exe'
    vs = subprocess.check_output([vswhere, '-latest', '-products', '*', '-requires',
                                  'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property',
                                  'installationPath'], text=True).strip()
    setup = Path(vs) / 'VC/Auxiliary/Build/vcvars64.bat'
    include = Path(os.environ.get('RENDER_GL_INCLUDE', REPO / 'build-vc180-m1/packages/include'))
    root = Path(tempfile.mkdtemp(dir=temp, prefix='avatar-'))
    print(root, flush=True)
    vert, frag = fixture()
    (root/'avatar.vert').write_text(vert, encoding='utf-8')
    (root/'avatar.frag').write_text(frag, encoding='utf-8')
    flags = ''
    if compare:
        # Pin the complete preceding readback implementation for a paired test.
        subject = 'e498405f5cd5e9c21fa12dbe83c59cbdaad31f69:indra/newview/render_extract/avatar_gpu.h'
        before = subprocess.check_output(['git', 'show', subject], cwd=REPO)
        (root/'avatar_before.h').write_bytes(before.replace(b'namespace render_extract', b'namespace before'))
        flags = f'/DPROBE_BASELINE /I"{root}"'
    (root/'fixture.cmd').write_text(f"""@echo off
call "{setup}" >nul
if errorlevel 1 exit /b 2
cl.exe /nologo /std:c++20 /EHsc /O2 /W4 /WX /wd4191 {flags} /I"{include}" "{HERE / 'avatar_test.cpp'}" user32.lib gdi32.lib opengl32.lib
if errorlevel 1 exit /b 3
avatar_test.exe
exit /b %errorlevel%
""")
    subprocess.run([root/'fixture.cmd'], cwd=root, env=dict(os.environ, TEMP=str(temp), TMP=str(temp)), check=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compare-readback', action='store_true', help='also time the original diagnostic')
    run(parser.parse_args().compare_readback)
