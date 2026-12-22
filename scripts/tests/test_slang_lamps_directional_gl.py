# SPDX-License-Identifier: GPL-3.0-or-later
"""Bitwise comparison of the shipped sun, moon, standard projector and temporal shadow stages.

Run python -B scripts/tests/test_slang_lamps_directional_gl.py on Windows with NumPy and GL 4.6.
The comparison includes the viewer's separately linked common geometric and temporal libraries.
"""
from pathlib import Path
import ctypes as C
import sys


HERE = Path(__file__).resolve().parent
WIDTH, HEIGHT = 131, 79  # intentionally not multiples of the compute group's width
SIZE = WIDTH, HEIGHT
FRAG, COMP, VERT = 0x8B30, 0x91B9, 0x8B31
VERSION = '#version 460\n'
VERTEX = VERSION + """
void main()
{
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p*2-1, 0, 1);
}
"""
SETTINGS = """
#define SHADOW_COMMON 1
#define SUN_SHADOW 1
#define SHADOW_COMMON_ONLY 1
#define SHADOW_FOOTPRINT_M 0.25
#define SHADOW_BIAS_TEXELS 1.
#define SHADOW_NORMAL_OFFSET_TEXELS 1.
#define SHADOW_PLANE_BIAS_MAX_TEXELS 8.
#define SHADOW_GRAD_MAX 10000.
"""
SCENE = """
uniform vec2 screen_res;
uniform float distanceFromEye;
uniform float slope;
vec4 getPosition(vec2 uv)
{
    vec2 p = (uv - .5) * vec2(9.,6.);
    return vec4(p, -distanceFromEye + p.y * slope, 1.);
}
float sampleDirectionalShadow(vec3, vec3, vec2);
float sampleProjectorShadow(vec3, vec3, vec2);
float sampleSpotShadow(vec3, vec3, int, vec2);
out vec4 result;
void main()
{
    vec2 uv = gl_FragCoord.xy / screen_res;
    vec3 n = normalize(vec3(0, -slope, 1.));
    vec3 p = getPosition(uv).xyz;
    result = vec4(sampleDirectionalShadow(p,n,uv), sampleProjectorShadow(p,n,uv),
                  sampleSpotShadow(p,n,0,uv), sampleSpotShadow(p,n,1,uv));
}
"""


def compare():
    import numpy as np
    from slang_gbuffer import (I, P, F, U, RGBA32F, RGBA, FLOAT, ATTACHMENT, FRAMEBUFFER, ROOT, D24,
                               fn, program, use)
    from slang_copy import texture

    def stage(name, candidate, defines=''):
        folders = {'shadowUtil': 'slang/sun', 'stochasticResolveUtilF': 'slang/post'}
        folder = folders.get(name, 'slang/lighting') if candidate else 'deferred'
        text = (ROOT / folder / (name + '.glsl')).read_text(encoding='utf-8')
        if candidate:
            assert text.count(VERSION) == 1
            if name != 'stochasticResolveUtilF':
                assert text.count('/*[EXTRA_CODE_HERE]*/') == 1
            text = text.replace(VERSION, '')
        return VERSION + defines + text

    fb, vao = U(), U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glBindVertexArray', None, U)(vao)
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(fb))
    fn('glBindFramebuffer', None, U, U)(FRAMEBUFFER, fb)
    fn('glViewport', None, I, I, I, I)(0, 0, *SIZE)
    loc = fn('glGetUniformLocation', I, U, C.c_char_p)
    one = fn('glUniform1f', None, I, F)
    integer = fn('glUniform1i', None, I, I)
    two = fn('glUniform2f', None, I, F, F)
    three = fn('glUniform3f', None, I, F, F, F)
    four = fn('glUniform4f', None, I, F, F, F, F)
    put = fn('glUniform4fv', None, I, I, P)
    mat = fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)
    bind = fn('glBindTextureUnit', None, U, U)
    full, half = texture(RGBA32F, SIZE), texture(0x881a, SIZE)

    def draw(compute=False, output=full):
        if compute:
            fn('glBindImageTexture', None, U, U, I, C.c_ubyte, I, U, U)(0, output, 0, 0, 0, 0x88b9, 0x881a)
            fn('glDispatchCompute', None, U, U, U)((WIDTH+15)//16, (HEIGHT+15)//16, 1)
            fn('glMemoryBarrier', None, U)(0x100 | 0x20 | 0x400)
        else:
            fn('glNamedFramebufferTexture', None, U, U, U, I)(fb, ATTACHMENT, output, 0)
            assert fn('glCheckNamedFramebufferStatus', U, U, U)(fb, FRAMEBUFFER) == 0x8cd5
            fn('glDrawArrays', None, U, I, I)(4, 0, 3)
        pixels = np.empty((HEIGHT, WIDTH, 4), dtype='f')
        fn('glGetTextureImage', None, U, I, I, I, I, P)(output, 0, RGBA, FLOAT, pixels.nbytes, pixels.ctypes.data)
        assert not fn('glGetError', U)() and np.isfinite(pixels).all()
        return pixels

    failures = []

    def report(label, images):
        a,b = map(np.stack, images)
        changed = (a.view('u4') != b.view('u4')).any(axis=-1)
        count = np.count_nonzero(changed)
        print(label, changed.size, 'pixels,', count, 'non-identical, peak per channel',
              np.max(np.abs(a-b), axis=(0,1,2)), flush=True)
        if count:
            failures.append(label)

    def directional(no_depth, side):
        # Four independently offset D24 maps. Sweep across the three
        # transition bands, the outer fade and the no-shadow distance.
        y, x = np.indices((side,side), dtype=np.float32)
        matrices = np.zeros((4,4,4), dtype='f')
        for i in range(4):
            z = .44 + (.02 * (3,6,12,24)[i])
            depth = z + .08 * np.sin(.21*x + .17*y + i) + .11 * np.cos(.094*y)
            depth = np.ascontiguousarray(depth, dtype='f')
            d = texture(D24, (side,side), pixels=depth.ctypes.data)
            bind(i,d)
            scale = (.08,.055,.04,.026)[i]
            matrices[i] = np.diag([scale,scale,-.02,1.])
            matrices[i,3,:3] = [.5,.5,.44]
        source = SETTINGS + ('#define SHADOW_COMMON_NO_DEPTH 1\n' if no_depth else '')
        samples = []
        for candidate in (False,True):
            common = stage('shadowUtil', candidate, source)
            prog = program([(VERT, VERTEX), (FRAG, VERSION + SCENE), (FRAG, common),
                            (FRAG, stage('shadowStochasticUtil', candidate, source))])
            use(prog)

            def slot(key):
                result = loc(prog,key.encode())
                assert result >= 0, key
                return result

            for i in range(4):
                integer(slot('shadowMap'+str(i)), i)
            mat(slot('shadow_matrix[0]'),4,0,matrices.ctypes.data)
            four(slot('shadow_clip'),4.,8.,16.,32.)
            two(slot('screen_res'),*SIZE)
            two(slot('shadow_res'),side,side)
            integer(slot('proj_shadow_atlas'),0)
            projector = np.array([[.4,0,0,0], [0,.5,0,0], [-.5,-.5,-15./12.8,-1.],
                                  [0,0,-33./12.8,0]], dtype='f')
            mat(slot('proj_shadow_matrix'),1,0,projector.ctypes.data)
            four(slot('proj_shadow_tile'),0.,0.,side,1./side)
            two(slot('proj_shadow_light_size'),.02,.02)
            cells = np.tile([0,0,side,side-32], (16,1)).astype('f')
            cells[3,2] = 0.  # a missing projector page remains lit
            put(slot('proj_shadow_cells[0]'),16,cells.ctypes.data)
            one(slot('spot_shadow_reach'),16.)
            values = []
            for frame in range(16):
                integer(slot('shadow_st_frame'),[0,1,7,31,63,64,127,254][frame%8])
                one(slot('distanceFromEye'),[1.5,4.,7.,8.5,13.,16.,27.,37.][frame%8])
                one(slot('slope'),[0.,.07,.6,1.2][frame%4])
                one(slot('shadow_light_size'),[.001,.009,.05,.22][(frame+frame//8)%4])
                three(slot('primary_light_dir'),.13 if frame<8 else -.25, .075,1.)
                one(slot('primary_shadow_strength'),0. if frame==14 else .6 if frame%3==0 else 1.)
                four(slot('proj_shadow_grid'),*([4,4,16,0] if frame%2 else [1,1,0,0]))
                value = draw()
                assert np.all(value[...,2:] == 1.)
                if frame in (7,14,15):
                    assert np.all(value[...,0] == 1.)
                values.append(value)
            assert np.any((values[0][...,0] > 0) & (values[0][...,0] < 1))
            assert np.any(values[1][...,1] < .99)
            samples.append(values)
            fn('glDeleteProgram',None,U)(prog)
        report(('normal' if no_depth else 'depth') + ' receiver ' + str(side), samples)

    for side in (544, 2576):
        directional(False,side)
        directional(True,side)

    rng = np.random.default_rng(349)
    raw, history, depth = [rng.uniform(.05,.95,(HEIGHT,WIDTH,4)).astype('f') for _ in range(3)]
    # The disabled-history control must be exact on the RGBA16F image path.
    raw = np.rint(raw * 1024.) / 1024.
    depth[...,0] = .25
    depth[::13,:,0] = 1.
    history[...,1] = 2.
    history[:,::9,1] = 3.
    for index,data in enumerate((raw,history,depth)):
        bind(index,texture(RGBA32F, SIZE, pixels=data.ctypes.data))
    inverse = np.diag([1.,1.,4.,1.]).astype('f')
    reproj = np.eye(4,dtype='f')
    reproj[3,:2] = [.6/WIDTH, -.8/HEIGHT]
    for compute in (False, True):
        samples = []
        for candidate in (False,True):
            engine = stage('stochasticResolveUtilF',candidate)
            kind = COMP if compute else FRAG
            stages = [] if compute else [(VERT, VERTEX)]
            entry = 'shadowStochasticResolve' + ('C' if compute else 'F')
            prog = program(stages + [(kind,stage(entry,candidate)), (kind,engine),
                                     (kind,stage('shadowStochasticResolveUtilF',candidate))])
            use(prog)
            for unit,key in enumerate((b'shadow_st_raw',b'shadow_st_history',b'depthMap')):
                integer(loc(prog,key),unit)
            one(loc(prog,b'stoch_weight'),.125)
            mat(loc(prog,b'inv_proj'),1,0,inverse.ctypes.data)
            mat(loc(prog,b'stoch_reproj'),1,0,reproj.ctypes.data)
            values = []
            for mode in range(9):
                integer(loc(prog,b'stoch_history_valid'),int(mode != 8))
                three(loc(prog,b'shadow_st_channel_valid'),mode&1,(mode>>1)&1,(mode>>2)&1)
                values.append(draw(compute,half if compute else full))
            assert np.array_equal(values[8][...,[0,2,3]],raw[...,[0,2,3]])
            assert np.array_equal(values[8][...,1],4*(1-2*depth[...,0]))
            assert not np.array_equal(values[0],values[7])
            samples.append(values)
        report('compute history' if compute else 'fragment history', samples)
    samples = []
    for candidate in (False,True):
        prog = program([(VERT,VERTEX),(FRAG,stage('shadowStochasticComposeF',candidate))])
        use(prog)
        integer(loc(prog,b'shadow_st_raw'),0)
        integer(loc(prog,b'shadow_st_resolved'),1)
        values = []
        for scale in (1.,.125):
            one(loc(prog,b'shadow_st_scale'),scale)
            image = draw()
            assert np.array_equal(image[...,1],raw[...,1]*scale)
            values.append(image)
        samples.append(values)
    report('compose', samples)
    assert not failures, failures


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('These controls require Python assertions')
    sys.path.insert(0, str(HERE.parent / 'perf'))
    from slang_gbuffer import run
    run(compare)
