# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual ring and draw-pool caller. --gpu also checks both pose paths on WGL."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
VIEWER = ROOT / 'indra/newview'
TEMP = ROOT / '.fixture-tmp/m01'


def compare_gpu():
    """Keep the live shader's dynamic choice of SSBO versus mat3x4 uniform array."""
    import ctypes as ct
    import numpy as np
    sys.path.insert(0, str(HERE/'mesh_vertex'))
    from driver import Driver, ROWS, STRIDE, require
    import programs
    import skin

    shader = VIEWER/'app_settings/shaders/class1/avatar/objectSkinV.glsl'
    source = shader.read_text(encoding='utf-8-sig')
    signature = 'mat4 getObjectSkinnedTransform()'
    method = source[source.index(signature):].replace(signature, 'mat4 getObjectSkinnedTransform(vec4 weight4)')
    declarations = ('uniform mat3x4 matrixPalette[MAX_JOINTS_PER_MESH_OBJECT];\n'
                    'uniform int skin_palette_offset;\n')
    count = 16384
    vertices = np.zeros((count, STRIDE//4), 'f4')
    vertices[:, :12] = np.random.default_rng(42).standard_normal((count, 12))
    vertices[:, 3], vertices[:, 7], vertices[:, 11] = 1, 0, np.sign(vertices[:, 11])
    vertices[:, 12:16] = skin.weights(count)
    indices = np.arange(count, dtype='u2')
    commands = np.array([[count, 1, 0, 0, 1]], dtype='u4')
    rows = np.zeros((2, ROWS, 4), 'f4')
    view = np.array([[.97321,0,.05293,0],[.15,-.8123,.1231,0],[.15937,.25265,.99345,0],[0,0,0,1]], 'f4')
    view[:3, 3] = -view[:3, :3] @ np.array([128,64,3576.92],'f4') - [0,0,6.12]
    proj = np.array([[1.241,0,.0682,0],[0,2.117,-.162,0],[0,0,-1.00013,-.100006],[0,0,-1,0]],'f4')
    lamp = view.copy()
    lamp[:3, 3] += [.175,.32,.222]
    rows[1, :24] = np.vstack([view.T,proj.T,(proj@view).T,lamp.T,proj.T,(proj@lamp).T])
    rows[1, 36, 3] = 1  # rigged
    palette = skin.palette()[skin.OFFSET:]
    stale = palette.copy()
    stale[::3, 3] += .125
    gl = Driver()
    try:
        location = gl.fn('glGetUniformLocation',ct.c_int,ct.c_uint,ct.c_char_p)
        integer = gl.fn('glUniform1i',None,ct.c_int,ct.c_int)
        matrices = gl.fn('glUniformMatrix3x4fv',None,ct.c_int,ct.c_int,ct.c_ubyte,ct.c_void_p)
        for shadow in (False, True):
            code = programs.reference(shadow=shadow)
            begin = code.index('const int skin_palette_offset')
            end = code.index('#undef MAX_JOINTS_PER_MESH_OBJECT')
            code = code[:begin] + declarations + method + '\n' + code[end:]
            program = gl.program(code)
            gl.ctx['use'](program)
            data = location(program,b'matrixPalette[0]')
            offset = location(program,b'skin_palette_offset')
            require(data >= 0 and offset >= 0, 'missing pose control')

            def draw(index, values):
                integer(offset, index)
                matrices(data, skin.JOINTS, 0, values.ctypes.data)
                return gl.draw(code, vertices, indices, commands, rows, candidate=False).view('u4')

            expected = draw(skin.OFFSET, stale)
            require(np.array_equal(draw(-1, palette), expected), 'uniform fallback changed a lane')
            changed = draw(-1, stale)[:, 0] != expected[:, 0]
            require(changed.any(axis=1).all(), 'stale-pose control missed a vertex')
            require(np.array_equal(draw(skin.OFFSET, stale), expected), 'SSBO recovery changed a lane')
        print(f'PASS {count} rigged vertices on main and shadow paths, stale control detected')
    finally:
        gl.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--gpu', action='store_true')
    args = parser.parse_args()
    TEMP.mkdir(parents=True, exist_ok=True)
    os.environ['TEMP'] = os.environ['TMP'] = os.environ['TMPDIR'] = str(TEMP)
    with tempfile.TemporaryDirectory(prefix='skin-palette-', dir=TEMP) as folder:
        work = Path(folder)
        # Compile both files unmodified, substituting only their viewer dependencies.
        for suffix in ('cpp', 'h'):
            shutil.copyfile(VIEWER/f'llskinpalettessbo.{suffix}', work/f'llskinpalettessbo.{suffix}')
        for name in ('llgl.h', 'llvoavatar.h', 'llglslshader.h', 'llviewerprecompiledheaders.h'):
            (work/name).touch()
        source = (VIEWER/'lldrawpool.cpp').read_text(encoding='utf-8-sig')
        start = source.index('namespace\n{\ninline void bind_skin_palette_to_shader(')
        end = source.index('\nvoid setup_texture_matrix(', start)
        (work/'caller.inc').write_text(source[:source.index('*/')+2] + '\n' + source[start:end],
                                       encoding='utf-8')
        exe = work / ('palette.exe' if os.name == 'nt' else 'palette')
        compiler = os.environ.get('CXX') or shutil.which('cl.exe') or 'g++'
        if Path(compiler).stem.lower() in ('cl', 'clang-cl'):
            flags = ['/nologo', '/std:c++17', '/EHsc', '/W4', '/WX', '/O2',
                     '/I'+str(work), '/I'+str(VIEWER), '/Fe:'+str(exe)]
        else:
            flags = ['-std=c++17', '-Wall', '-Wextra', '-Werror', '-O2',
                     '-I', work, '-I', VIEWER, '-o', exe]
        subprocess.run([compiler, *flags, HERE/'skin_palette_wait.cpp'], cwd=work, check=True)
        subprocess.run([exe], cwd=work, check=True, timeout=30)
    if args.gpu:
        compare_gpu()


if __name__ == '__main__':
    main()
