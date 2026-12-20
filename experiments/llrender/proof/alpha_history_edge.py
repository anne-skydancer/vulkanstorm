# SPDX-License-Identifier: GPL-3.0-or-later
"""Does an empty neighbour change transparent history acceptance on the GPU?

Windows, repo root, no viewer. Feed controlled post-measurement inputs into
the production resolve and its shared utility. Save aggregates with --record.
"""
import argparse
import ctypes as C
import hashlib
import json
import runpy
from unittest.mock import patch

import numpy as np

from cloud_edge import HERE, ROOT, SOURCE, VERT, U, I, P, F, FB, COLOR, FLOAT, RGBA, RGBA16F, require

W, H, RG16F, RG, RED, R8 = 64, 32, 0x822F, 0x8227, 0x1903, 0x8229


def test(gl):
    fn = gl['fn']
    vao = U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glBindVertexArray', None, U)(vao)
    files = [SOURCE/'alphaStochasticResolveF.glsl', SOURCE/'stochasticResolveUtilF.glsl']
    program = gl['program']([(0x8B31, VERT)] + [
        (0x8B30, '#version 460 core\n'+p.read_text(encoding='utf-8')) for p in files])
    gl['use'](program)
    names = (U*7)()
    fn('glCreateTextures', None, U, I, P)(0x0DE1, len(names), names)
    storage = fn('glTextureStorage2D', None, U, I, U, I, I)
    upload = fn('glTextureSubImage2D', None, U, I, I, I, I, I, U, U, P)
    bind = fn('glBindTextureUnit', None, U, U)
    uniforms = fn('glGetUniformLocation', I, U, C.c_char_p)
    assign = fn('glUniform1i', None, I, I)
    matrix = fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)
    draw = fn('glDrawArrays', None, U, I, I)
    read = fn('glGetTextureImage', None, U, I, U, U, I, P)
    fb = U()
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(fb))
    for k, fmt in enumerate((RGBA16F, RGBA16F, RGBA16F, RG16F, R8, RGBA16F, RG16F)):
        storage(names[k], 1, fmt, W, H)
    for k, key in enumerate(('current','aux','history','extra','mask')):
        loc = uniforms(program, ('alpha_st_'+key).encode())
        require(loc >= 0, key)
        assign(loc, k)
        bind(k, names[k])
    for i in range(2):
        fn('glNamedFramebufferTexture', None, U, U, U, I)(fb, COLOR+i, names[5+i], 0)
    fn('glNamedFramebufferDrawBuffers', None, U, I, P)(fb, 2, (U*2)(COLOR, COLOR+1))
    require(fn('glCheckNamedFramebufferStatus', U, U, U)(fb, FB) == 0x8CD5, 'incomplete framebuffer')
    fn('glBindFramebuffer', None, U, U)(FB, fb)
    fn('glViewport', None, I, I, I, I)(0, 0, W, H)
    assign(uniforms(program, b'stoch_history_valid'), 1)
    fn('glUniform1f', None, I, F)(uniforms(program, b'stoch_weight'), .125)

    def put(slot, data):
        upload(names[slot], 0, 0, 0, W, H, {4: RGBA, 2: RG, 1: RED}[data.shape[2]], FLOAT, data.ctypes.data)

    # A red pane of alpha 1/2 over a blue one of the same opacity.
    # All samples accumulate the front, four also accumulate the back.
    x = W//2
    cur = np.zeros((H, W, 4), dtype='f4')
    cur[:, x:] = (.5, 0, .25, .75)
    history = cur.copy()
    history[:, x:] = (.45, 0, .30, .75)
    put(0, cur)
    put(2, history)
    extra = np.zeros((H, W, 2), dtype='f4')
    extra[:, x:, 0] = .75
    put(3, extra)
    put(4, (cur[..., 3:] > 0).astype('f4'))
    aux = np.zeros_like(cur)
    grain = .75*np.sqrt((1/18)/(36/5-1))
    aux[:, x:] = (grain, .75, .0625, .0625-1/1024)

    def measure(neighbour_z, slide):
        # A masked-out pixel carries 1 - opaque depth for both depths.
        aux[:, :x, 2:] = 1.-neighbour_z
        put(1, aux)
        # Reprojection shifts right by slide pixels at z=.9375, zero
        # at sky, and 63/64 of slide at the second transparent layer.
        m = np.eye(4, dtype='f4')
        m[0, 2] = -slide*16/W
        m[0, 3] = -m[0, 2]
        matrix(uniforms(program, b'stoch_reproj'), 1, 0, m.T.copy().ctypes.data_as(P))
        draw(4, 0, 3)
        color = np.empty_like(cur)
        read(names[5], 0, RGBA, FLOAT, color.nbytes, color.ctypes.data)
        read(names[6], 0, RG, FLOAT, extra.nbytes, extra.ctypes.data)
        require(gl['gl'].glGetError() == 0, 'GL error')
        require(np.all(extra[:, x:x+2, 0] == .75), 'total changed')
        return dict(edge_left_out=float(extra[:, x, 1].mean()),
                    interior_left_out=float(extra[:, x+1, 1].mean()),
                    edge_red=float(color[:, x, 0].mean()), interior_red=float(color[:, x+1, 0].mean()))

    cases = {f'{surface}_{slide:g}': measure(z, slide)
             for surface, z in (('wall', .9453125), ('sky', 1.))
             for slide in (0., .25, .5, .75, 1.)}
    require(cases['sky_0'] == cases['wall_0'], 'static control')
    require(cases['wall_1']['edge_left_out'] == cases['sky_1']['interior_left_out'] == 0 and
            cases['sky_1']['edge_left_out'] == 1, 'reassess history acceptance')
    return dict(spdx='GPL-3.0-or-later', gpu=gl['get_string'](0x1F01).decode(),
                driver=gl['get_string'](0x1F02).decode(),
                shaders={p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in files},
                scope='One resolve with controlled inputs. Near and far z=.9375 and .9384765625. Only masked-out neighbour depths differ. Slide in pixels at the near layer. Red is uncorrected history before smoothing and composite.',
                results=cases)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    with patch('sys.argv', ['gl_test_context.py']):
        ctx = runpy.run_path(str(ROOT/'scripts/perf/gl_test_context.py'))
    try:
        report = test(ctx)
    finally:
        ctx['gl'].wglMakeCurrent(None, None)
        ctx['gl'].wglDeleteContext(ctx['context'])
        ctx['user'].ReleaseDC(ctx['window'], ctx['hdc'])
        ctx['user'].DestroyWindow(ctx['window'])
    text = json.dumps(report, indent=2, allow_nan=False)+'\n'
    if args.record:
        (HERE.parent/'evidence/alpha-history-edge.json').write_bytes(text.encode('ascii'))
    print(text, end='')


if __name__ == '__main__':
    main()
