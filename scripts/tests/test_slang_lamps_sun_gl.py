# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the viewer's Legacy sun, moon, spot and SSAO resolves on GL 4.6.

Run python -B scripts/tests/test_slang_lamps_sun_gl.py with NumPy on Windows.
Reference shaders are the immutable viewer sources in class1 and class2.
"""
import ctypes as C
from pathlib import Path
import sys


HERE = Path(__file__).resolve().parent
WIDTH, HEIGHT = 131, 79
SIZE = WIDTH, HEIGHT
VERSION = '#version 460\n'
SURFACE = VERSION + """
uniform float cameraDepth;
uniform float tilt;
vec4 getPosition(vec2 uv)
{
    vec2 p = (uv - .5) * vec2(8., 6.);
    return vec4(p, -cameraDepth + p.y * tilt, 1.);
}
vec4 getNorm(vec2 uv)
{
    vec3 n = normalize(vec3(uv.x - .5, -tilt, 1.));
    if (uv.y < .10) n = vec3(0.);
    if (uv.y > .90) n = vec3(1.,0.,0.);
    return vec4(n, 1.);
}
float calcAmbientOcclusion(vec4 p, vec3 n, vec2 uv)
{
    return uv.x*.85 + uv.y*.4 - .1 + n.z*.05;
}
"""


def compare():
    import numpy as np
    from slang_gbuffer import (I, P, F, U, RGBA32F, RGBA, FLOAT, ATTACHMENT, FRAMEBUFFER, ROOT, D24,
                               FRAGMENT, VERTEX, LINEAR, fn, program, use)
    from slang_copy import texture, geometry

    geometry()
    fb = U()
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(fb))
    fn('glBindFramebuffer', None, U, U)(FRAMEBUFFER, fb)
    fn('glViewport', None, I, I, I, I)(0, 0, *SIZE)
    colour = texture(RGBA32F, SIZE)
    fn('glNamedFramebufferTexture', None, U, U, U, I)(fb, ATTACHMENT, colour, 0)
    assert fn('glCheckNamedFramebufferStatus', U, U, U)(fb, FRAMEBUFFER) == 0x8cd5
    param = fn('glTextureParameteri', None, U, U, I)
    bind = fn('glBindTextureUnit', None, U, U)
    loc = fn('glGetUniformLocation', I, U, C.c_char_p)
    one = fn('glUniform1f', None, I, F)
    integer = fn('glUniform1i', None, I, I)
    two = fn('glUniform2f', None, I, F, F)
    three = fn('glUniform3f', None, I, F, F, F)
    four = fn('glUniform4f', None, I, F, F, F, F)
    mat = fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)
    read = fn('glGetTextureImage', None, U, I, I, I, I, P)

    # Cover all four cascades, overlap between splits and far fade. The last
    # two matrices use perspective and a depth comparison, as on Legacy spots.
    side = 544
    matrices = np.zeros((6,4,4), dtype='f')
    y,x = np.indices((side,side), dtype='f')
    for i in range(6):
        if i < 4:
            scale = (.08,.055,.04,.026)[i]
            matrices[i] = np.diag([scale,scale,-.02,1.])
            matrices[i,3,:3] = [.5,.5,.44]
            z = .44 + (.02 * (3,6,12,24)[i])
        else:
            matrices[i] = [[.2,0,0,0], [0,.45,0,0], [-.5,-.5,-1.01,-1.], [0,0,-1.,0]]
            z = .8
        pixels = z + .08 * np.sin(.21*x + .17*y + i) + .11 * np.cos(.094*y + i)
        pixels = np.ascontiguousarray(pixels, dtype='f')
        depth = texture(D24, (side,side), pixels=pixels.ctypes.data)
        param(depth, 0x884c, 0x884e)  # GL_COMPARE_REF_TO_TEXTURE
        param(depth, 0x884d, 0x0203)  # GL_LEQUAL
        param(depth, 0x2800, LINEAR)
        param(depth, 0x2801, LINEAR)
        bind(i,depth)

    def evaluate(detail, ao, candidate):
        defines = ('#define SUN_SHADOW 1\n' if detail >= 1 else '')
        if detail >= 2:
            defines += '#define SPOT_SHADOW 1\n'

        def stage(name):
            base = ROOT if name == 'shadowUtil' else ROOT.parent / 'class2'
            folder = ROOT / 'slang/sun' if candidate else base / 'deferred'
            text = (folder / (name + '.glsl')).read_text(encoding='utf-8')
            if candidate:
                assert text.count(VERSION) == text.count('/*[EXTRA_CODE_HERE]*/') == 1
                return text.replace('/*[EXTRA_CODE_HERE]*/', defines)
            return VERSION + defines + text

        prog = program([(VERTEX,stage('sunLightV')), (FRAGMENT,SURFACE),
                        (FRAGMENT,stage('sunLightSSAOF' if ao else 'sunLightF')),
                        (FRAGMENT,stage('shadowUtil'))])
        use(prog)
        assert fn('glGetAttribLocation', I, U, C.c_char_p)(prog,b'position') == 0

        def slot(name):
            index = loc(prog,name.encode())
            assert index >= 0, name
            return index

        if detail:
            count = 6 if detail == 2 else 4
            mat(slot('shadow_matrix[0]'), count, 0, matrices.ctypes.data)
            for i in range(count):
                integer(slot('shadowMap' + str(i)), i)
            four(slot('shadow_clip'),4.,8.,16.,32.)
            two(slot('shadow_res'),side,side)
            one(slot('shadow_bias'),-.00093)
            one(slot('shadow_offset'),.0127)
        if detail >= 2:
            two(slot('proj_shadow_res'),side,side)
            one(slot('spot_shadow_bias'),-.00122)
            one(slot('spot_shadow_offset'),.0078)

        frames = []
        for i in range(16):
            if detail:
                one(slot('cameraDepth'),[1.5,4.,7.,8.5,13.,16.,27.,37.][i%8])
                one(slot('tilt'),(0.,.07,.6,1.2)[i%4])
                three(slot('primary_light_dir'),.13 if i<8 else -.25, .075,1.)
                one(slot('primary_shadow_strength'),0. if i==14 else .6 if i%3==0 else 1.)
            if detail >= 2:
                one(slot('spot_shadow_reach'),16. if i<8 else 0.)
            pixels = np.empty((HEIGHT,WIDTH,4), dtype='f')
            fn('glDrawArrays', None, U, I, I)(4, 0, 3)
            read(colour, 0, RGBA, FLOAT, pixels.nbytes, pixels.ctypes.data)
            assert not fn('glGetError', U)() and np.isfinite(pixels).all()
            assert np.all((pixels >= 0.) & (pixels <= 1.))
            frames.append(pixels)
        fn('glDeleteProgram',None,U)(prog)
        a = np.stack(frames)
        assert np.any(a[...,1] < .99) == ao and a[...,1].max() == 1.
        assert np.any(a[...,0] < .99) == (detail > 0)
        assert np.all(a[[7,14,15],...,0] == 1.)
        assert np.any(a[...,2] < .99) == (detail == 2)
        assert np.any(a[...,3] < .99) == (detail == 2)
        if detail == 2:
            assert np.any(a[...,2] != a[...,3]) and np.all(a[7,...,2:] == 1.)
        return a

    failures = []
    for detail in range(3):
        for ao in (False,True):
            a,b = (evaluate(detail,ao,candidate) for candidate in (False,True))
            changed = (a.view('u4') != b.view('u4')).any(axis=-1)
            count = np.count_nonzero(changed)
            print('Legacy', detail, 'SSAO', ao, changed.size, 'pixels,', count,
                  'non-identical, peak per channel', np.max(np.abs(a-b), axis=(0,1,2)), flush=True)
            if count:
                failures.append((detail,ao))
    assert not failures, failures


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('These controls require Python assertions')
    sys.path.insert(0, str(HERE.parent / 'perf'))
    from slang_gbuffer import run
    run(compare)
