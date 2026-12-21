# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare GL 4.6 direct lights against their unmodified reference shaders.

Windows, NumPy. Run python -B scripts/tests/test_slang_lamps_gl.py for
scalar/Legacy or append --reference b1ddf2d9119 to also compare the
generated #708 proxy and packet shaders from a local commit. The real
deferred utility and sRGB library provide the BRDF and reconstruction.
"""
import argparse
import ctypes as C
from functools import lru_cache
from pathlib import Path
import subprocess
import sys


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
ASSETS = Path('indra/newview/app_settings/shaders')
SIZE = (97, 63)
HEADER = """
#define GBUFFER_FLAG_HAS_PBR 0.67
#define GET_GBUFFER_FLAG(data, flag) (abs(data-flag)<0.1)
#define SHADOW_BIAS_TEXELS 1.0
#define SHADOW_NORMAL_OFFSET_TEXELS 1.0
#define SHADOW_PLANE_BIAS_MAX_TEXELS 8.0
struct GBufferInfo { vec4 albedo; vec4 specular; vec3 normal; vec4 emissive; float gbufferFlag; float envIntensity; };
"""
SCENE = """
GBufferInfo getGBuffer(vec2 p)
{
    vec3 n = normalize(vec3(0.9*p.x-0.45,0.8*p.y-0.4,p.y < 0.17 ? -1.0 : 1.0));
    return GBufferInfo(vec4(.7,.5,.4,1), vec4(.25,.55,.3,.2), n, vec4(0),
                       p.x<.5 ? GBUFFER_FLAG_HAS_PBR : .34, .15);
}
vec3 shadowNormalOffsetPos(vec3 pos,vec3 n,float s,float texel) { return pos+n*s*texel; }
vec3 shadowReceiverGeometry(vec2 tc,vec3 p,vec3 n,vec3 l,out float s) { s=.2; return n; }
vec3 atmosFragLightingLinear(vec3 light,vec3 additive,vec3 atten) { return light; }
vec4 decodeNormal(vec4 n) { return n; }
"""
POOL = """
float sampleProjectorShadow(vec3 p, vec3 n, vec2 uv)
{
    return .25 + .75 * uv.x;
}
"""


@lru_cache(maxsize=None)
def source(path, ref=None):
    if ref:
        return subprocess.check_output(['git', 'show', ref + ':' + path.as_posix()], cwd=REPO,
                                       text=True, encoding='utf-8')
    return (REPO / path).read_text(encoding='utf-8')


def link(mode, count, candidate, reference):
    from slang_gbuffer import VERTEX, FRAGMENT, program

    packet, proxy = mode.startswith('packet'), mode.startswith('proxy')
    spot, screen = 'spot' in mode, 'screen' in mode
    pooled = 'pool' in mode or packet or proxy
    multi = mode == 'multi'
    defines = HEADER + f'#define LIGHT_COUNT {count}\n'
    if pooled:
        defines += '#define PROJECTOR_SHADOW_POOL 1\n'
    if screen and spot:
        defines += '#define MULTI_SPOTLIGHT 1\n'
    if 'all' in mode:
        defines += '#define PROJECTOR_SHADOW_NO_FACING_SKIP 1\n'
    redirection = ''
    if packet or proxy:
        redirection = '#define sampleProjectorShadow sampleLampWithContact\n#define PROXY_LAMP 1\n'
        if packet:
            redirection += '#define PACKET_LAMP 1\n'

    def shader(kind, name, category='class3/deferred', direct=False, previous=False):
        version = '#version 460\n'
        mapped = (category == 'class3/deferred' and not previous) or name == 'deferredUtil'
        if mapped and candidate:
            category = 'class1/slang/gbuffer_light' if name == 'deferredUtil' else 'class3/slang/lighting'
        elif not previous and not candidate:
            version = '#version 420\n'
        text = source(ASSETS / category / (name + '.glsl'), reference if previous and not candidate else None)
        if mapped and candidate:
            assert text.count('#version 460\n') == 1
            text = text.replace('#version 460\n', '')
        return kind, version + defines + (redirection if direct else '') + text

    if packet:
        vert = shader(VERTEX, 'packetLightV', previous=True)
        frag = shader(FRAGMENT, 'packetSpotF' if spot else 'packetPointF', direct=True, previous=True)
    elif proxy and not spot:
        vert = shader(VERTEX, 'proxyPointV', previous=True)
        frag = shader(FRAGMENT, 'proxyPointF', direct=True, previous=True)
    else:
        vert = shader(VERTEX, 'multiPointLightV' if multi or screen else 'pointLightV')
        frag = shader(FRAGMENT, 'multiPointLightF' if multi else 'spotLightF' if spot else 'pointLightF', direct=True)
    common = 'class1/deferred'
    stages = [vert, frag, shader(FRAGMENT, 'deferredUtil', common),
              shader(FRAGMENT, 'srgbF', 'class1/environment')]
    if packet or proxy:
        stages += [shader(FRAGMENT, 'lampContactF', common, True, True),
                   shader(FRAGMENT, 'packetLampF' if packet else 'proxyLampF', common, previous=True)]
    stages.append((FRAGMENT, '#version 460\n' + defines + SCENE + (POOL if mode.startswith('pool') else '')))
    return program(stages)


def targets(np):
    from slang_gbuffer import (I, P, S, U, RGBA32F, FRAMEBUFFER, ATTACHMENT, fn)
    from slang_copy import texture

    vao, vbo, fb = U(), U(), U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glCreateBuffers', None, I, P)(1, C.byref(vbo))
    data = np.array([[-1,-1,0], [3,-1,0], [-1,3,0]], np.float32)
    fn('glNamedBufferStorage', None, U, S, P, U)(vbo, data.nbytes, data.ctypes.data, 0)
    fn('glVertexArrayVertexBuffer', None, U, U, U, S, I)(vao, 0, vbo, 0, data.strides[0])
    fn('glBindVertexArray', None, U)(vao)
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(fb))
    out = texture(RGBA32F, SIZE)
    fn('glNamedFramebufferTexture', None, U, U, U, I)(fb, ATTACHMENT, out, 0)
    assert fn('glCheckNamedFramebufferStatus', U, U, U)(fb, FRAMEBUFFER) == 0x8cd5
    fn('glBindFramebuffer', None, U, U)(FRAMEBUFFER, fb)
    fn('glViewport', None, I, I, I, I)(0, 0, *SIZE)
    fn('glEnableVertexArrayAttrib', None, U, U)(vao, 0)
    fn('glVertexArrayAttribFormat', None, U, U, I, U, C.c_ubyte, U)(vao, 0, 3, 0x1406, 0, 0)
    fn('glVertexArrayAttribBinding', None, U, U, U)(vao, 0, 0)
    rng = np.random.default_rng(411)
    for unit, side in ((1, 8), (2, 32), (3, 64), (4, 8), (5, 544)):
        pixels = rng.uniform(.1, .9, (side, side, 4)).astype('f')
        if unit == 1:
            pixels[..., 0] = .25
        if unit == 5:
            y, x = np.indices((side, side))
            pixels[..., 0] = np.where(((x//43 + y//49) % 2) != 0, .92, 1.)
        tex = texture(RGBA32F, (side, side), 4 if unit == 3 else 1, pixels.ctypes.data)
        if unit == 5:
            for key in (0x2800, 0x2801):
                fn('glTextureParameteri', None, U, U, I)(tex, key, 0x2600)
        fn('glBindTextureUnit', None, U, U)(unit, tex)
    return out


def draw(np, out, prog, count, mode, classic):
    from slang_gbuffer import I, P, F, U, FLOAT, RGBA, fn, use

    use(prog)

    def loc(name):
        return fn('glGetUniformLocation', I, U, C.c_char_p)(prog, name.encode())

    def mat(name, value):
        data = np.ascontiguousarray(value, dtype='f')
        fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)(loc(name), 1, 0, data.ctypes.data)

    def put(name, value):
        data = np.ascontiguousarray(value, dtype='f')
        fn('glUniform4fv', None, I, I, P)(loc(name), data.size//4, data.ctypes.data)

    assert fn('glGetAttribLocation', I, U, C.c_char_p)(prog, b'position') == 0
    projection = np.array([[.5,0,0,0], [0,.5,0,0], [-.5,-.5,-10/9.95,-1], [0,0,-.5/9.95,0]], 'f')
    matrix = np.eye(4, dtype='f') if 'point' in mode else projection
    grid = [-1,.05,10,16] if 'point' in mode else [1,1,0,1]
    tile = [0,0,544,1/544]
    colour = [.24,.31,.16,.3]
    screen = 'screen' in mode
    radius = -4 if screen and (mode.startswith('packet') or 'point' in mode) else 4
    mat('inv_proj', np.diag([1.5,1.3,5.4,1.]))
    mat('modelview_matrix', np.eye(4))
    mat('modelview_projection_matrix', np.diag([.25,.25,.25,1.]))
    mat('projection_matrix', np.diag([1/1.5,1/1.3,1/5.4,1.]))
    mat('proj_mat', projection)
    mat('proj_shadow_matrix', matrix)
    for name, value in (('depthMap', 1), ('lightFunc', 2), ('projectionMap', 3), ('lightMap', 4),
                        ('proj_shadow_atlas', 5), ('classic_mode', classic), ('proj_shadow_idx', classic)):
        fn('glUniform1i', None, I, I)(loc(name), value)
    for name, value in (('size', radius), ('falloff', colour[-1]), ('proj_lod', 3), ('proj_range', 4),
                        ('proj_focus', .3), ('proj_ambiance', .3), ('shadow_fade', .08), ('far_z', -4)):
        fn('glUniform1f', None, I, F)(loc(name), value)
    for name, value in (('proj_n', [0,0,-1]), ('proj_p', [0,0,-.05]), ('color', colour[:3])):
        fn('glUniform3f', None, I, F, F, F)(loc(name), *value)
    fn('glUniform2f', None, I, F, F)(loc('proj_shadow_light_size'), .01, .01)
    put('proj_shadow_tile', tile)
    put('proj_shadow_grid', grid)
    cells = np.tile([0,0,544,512], (16,1))
    put('proj_shadow_cells[0]', cells)
    if mode.startswith('packet'):
        data = np.zeros((44,4), 'f')
        data[0, 3], data[1] = radius, colour
        data[2, 1:3] = [1, .01]
        data[3:7], data[7], data[8], data[10:26] = matrix, tile, grid, cells
        data[32:36], data[36], data[37] = projection, [0,0,-.05,.05], [0,0,-1,.3]
        data[38, 3], data[39, :2] = 4., [3.,.3]
        put('lampData[0]', data)
    if mode == 'multi':
        points = np.random.default_rng(718).uniform(-1., 1., (count,4))
        points[:,3] = np.linspace(4., 1., count)
        put('light[0]', points)
        put('light_col[0]', np.tile(colour, (count,1)))
    fn('glClearBufferfv', None, U, I, P)(0x1800, 0, (F * 4)(-1,-1,-1,-1))
    fn('glDrawArrays', None, U, I, I)(4, 0, 3)
    pixels = np.empty((SIZE[1], SIZE[0], 4), dtype='f')
    fn('glGetTextureImage', None, U, I, U, U, I, P)(out, 0, RGBA, FLOAT, pixels.nbytes, pixels.ctypes.data)
    assert not fn('glGetError', U)(), mode
    assert np.isfinite(pixels).all() and pixels[..., :3].max() > 0, mode
    return pixels


def compare(reference):
    import numpy as np
    from slang_gbuffer import U, fn

    out = targets(np)
    modes = ['point', 'legacy-spot', 'legacy-spot-screen', 'pool-spot',
             'pool-spot-screen', 'pool-spot-screen-all', 'multi']
    if reference:
        modes += ['proxy-point', 'proxy-point-screen', 'proxy-spot', 'proxy-spot-screen',
                  'packet-point-screen', 'packet-spot-screen']
    mismatches = []
    for mode in modes:
        compared, changed, peak = 0, 0, 0.
        for count in range(1, 17 if mode == 'multi' else 2):
            programs = [link(mode, count, candidate, reference) for candidate in (False, True)]
            for classic in (0, 1):
                a, b = [draw(np, out, p, count, mode, classic) for p in programs]
                assert np.array_equal(a[..., 3], b[..., 3]), (mode, count, 'coverage')
                compared += a.shape[0] * a.shape[1]
                changed += int((a.view('u4') != b.view('u4')).any(axis=2).sum())
                peak = max(peak, float(np.max(np.abs(a - b))))
            for prog in programs:
                fn('glDeleteProgram', None, U)(prog)
        print(mode, compared, 'pixels,', changed, 'non-identical, max absolute delta', peak, flush=True)
        # Compare float bits including signed zero. This migration must not
        # consume the existing packet-vs-scalar comparison's error allowance.
        if changed:
            mismatches.append(mode)
    assert not mismatches, mismatches


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference', help='local ref for the pre-migration packet and proxy programs')
    args = parser.parse_args()
    if not __debug__:
        raise RuntimeError('These controls require Python assertions')
    if args.reference:
        args.reference = subprocess.check_output(['git', 'rev-parse', '--verify', '--end-of-options',
                                                  args.reference + '^{commit}'], cwd=REPO, text=True).strip()
    sys.path.insert(0, str(HERE.parent / 'perf'))
    sys.argv = sys.argv[:1]
    from slang_gbuffer import run
    run(lambda: compare(args.reference))
