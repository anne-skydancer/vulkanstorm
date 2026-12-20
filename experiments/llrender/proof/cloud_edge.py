# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual cloud silhouette gates without noise, alpha or sky changes.

Windows, repo root, no viewer. Run with --record to replace only the aggregate.
The controlled trace returns constant radiance, transmission and distance. The
original trace entry point, reconstruction and composite shaders run on the GPU.
"""
import argparse
import ctypes as C
import hashlib
import json
from pathlib import Path
import runpy
from unittest.mock import patch

import numpy as np

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
SOURCE = ROOT/'indra/newview/app_settings/shaders/class1/deferred'
TARGET = HERE.parent/'evidence/cloud-edge.json'
W, H = 64, 32
U, I, P, F = C.c_uint, C.c_int, C.c_void_p, C.c_float
FB, COLOR, FLOAT, RGBA = 0x8D40, 0x8CE0, 0x1406, 0x1908
RGBA16F, R16F, D24, DEPTH = 0x881A, 0x822D, 0x81A6, 0x1902
VERT = """#version 460 core
void main() {
    vec2 p=vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position=vec4(p*2.-1.,1.,1.);
}"""
CONSTANT = """
void cv_trace(vec3 dir,float jitter,bool still,out vec3 col,out float T,out float depth) {
    col=vec3(0.25);
    T=0.125;
    depth=2.;
}"""


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def test(gl):
    fn = gl['fn']
    vao = U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glBindVertexArray', None, U)(vao)
    new = fn('glCreateTextures', None, U, I, P)
    storage = fn('glTextureStorage2D', None, U, I, U, I, I)
    upload = fn('glTextureSubImage2D', None, U, I, I, I, I, I, U, U, P)
    parameter = fn('glTextureParameteri', None, U, U, I)
    bind = fn('glBindTextureUnit', None, U, U)
    new_fb = fn('glCreateFramebuffers', None, I, P)
    attach = fn('glNamedFramebufferTexture', None, U, U, U, I)
    select = fn('glNamedFramebufferDrawBuffers', None, U, I, P)
    status = fn('glCheckNamedFramebufferStatus', U, U, U)
    target = fn('glBindFramebuffer', None, U, U)
    viewport = fn('glViewport', None, I, I, I, I)
    draw = fn('glDrawArrays', None, U, I, I)
    read = fn('glReadPixels', None, I, I, I, I, U, U, P)
    loc = fn('glGetUniformLocation', I, U, C.c_char_p)
    assign = fn('glUniform1i', None, I, I)
    vec = fn('glUniform4f', None, I, F, F, F, F)
    matrix = fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)
    hashes = {}

    def image(scale, fmt=RGBA16F, linear=False):
        name = U()
        new(0x0DE1, 1, C.byref(name))
        storage(name, 1, fmt, W//scale, H//scale)
        for q in (0x2800, 0x2801):
            parameter(name, q, 0x2601 if linear else 0x2600)
        for q in (0x2802, 0x2803):
            parameter(name, q, 0x812F)
        return name

    def framebuffer(*textures):
        fb = U()
        new_fb(1, C.byref(fb))
        for i, t in enumerate(textures):
            attach(fb, COLOR+i, t, 0)
        select(fb, len(textures), (U*len(textures))(*(COLOR+i for i in range(len(textures)))))
        require(status(fb, FB) == 0x8CD5, 'incomplete target')
        return fb

    def shader(name, stub=''):
        path = SOURCE/('cloudsVol'+name+'F.glsl')
        hashes[path.name] = hashlib.sha256(path.read_bytes()).hexdigest()
        frag = '#version 460 core\n'+path.read_text(encoding='utf-8')+stub
        return gl['program']([(0x8B31, VERT), (0x8B30, frag)])

    def depth_upload(name, z):
        upload(name, 0, 0, 0, W, H, DEPTH, FLOAT, z.ctypes.data)

    # xy in NDC maps to direction (x,y,1). The inverse swizzle is identical.
    vp = np.eye(4, dtype='f4')[[0, 1, 3, 2]]

    def render(program, fb, scale, i, valid, textures, move=0):
        gl['use'](program)
        target(FB, fb)
        viewport(0, 0, W//scale, H//scale)
        for slot, (key, name) in enumerate(textures.items()):
            where = loc(program, key.encode())
            require(where >= 0, key)
            assign(where, slot)
            bind(slot, name)
        vec(loc(program, b'cv_sizes'), W, H, W//2, H//2)
        vec(loc(program, b'cv_frame'), i, int(valid), 0, 0)
        vec(loc(program, b'cv_delta'), move, 0, 0, int(valid))
        for name in (b'cv_inv_vp', b'cv_prev_vp'):
            matrix(loc(program, name), 1, 0, vp.ctypes.data)
        draw(4, 0, 3)

    trace, recon, compose = shader('Trace', CONSTANT), shader('Recon'), shader('Composite')
    actual, full, padded = image(1, D24), image(1, D24), image(1, D24)
    depth_upload(full, np.ones((H, W), dtype='f4'))
    fresh, distance = image(4), image(4, R16F)
    first = framebuffer(fresh, distance)
    h = [image(2, linear=True) for _ in range(2)]
    second = [framebuffer(t) for t in h]
    final = framebuffer(image(1))
    output = np.empty((H, W, 4), dtype='f4')

    def sequence(trace_mask, recon_mask, edges, phase=0, motion=False, pad=0, sloped=False):
        rows = []
        for f, x in enumerate(edges):
            edge = np.arange(H) // 2 - 8 if sloped else np.zeros(H, dtype=int)
            edge += x
            mask = np.arange(W)[None, :] >= edge[:, None]
            z = np.where(mask, 1., .5).astype('f4')
            depth_upload(actual, z)
            trace_depth = actual if trace_mask else full
            if pad:
                # Binary dilation in full-resolution pixels. Change only
                # the depth input seen by the trace. Keep the actual edge
                # for the reconstruction and the far-plane depth test.
                window = np.lib.stride_tricks.sliding_window_view(
                    np.pad(mask, pad, mode='edge'), (2*pad+1, 2*pad+1))
                dilated = window.any(axis=(-2,-1))
                depth_upload(padded, np.where(dilated, 1., .5).astype('f4'))
                trace_depth = padded
            i = f+phase
            move = (edges[f-1]-x)*.0000625 if f and motion else 0.
            render(trace, first, 4, i, f > 0, {'depthMap': trace_depth})
            render(recon, second[f % 2], 2, i, f > 0,
                   {'depthMap': actual if recon_mask else full, 'cloud_vol_trace': fresh,
                    'cloud_vol_tdepth': distance, 'cloud_vol_history': h[1-f % 2]}, move)
            render(compose, final, 1, i, f > 0, {'cloud_vol_history': h[f % 2]})
            read(0, 0, W, H, RGBA, FLOAT, output.ctypes.data)
            # Apply the far-plane depth test and dst * T + L on the CPU.
            sky = output[..., 0] + output[..., 3]
            require(gl['gl'].glGetError() == 0 and np.isfinite(sky).all(), 'GL or readback fault')
            err = np.where(mask, np.abs(sky - .375), 0.)
            require(np.all(err[np.arange(W)[None,:] >= edge[:,None] + 8] == 0), 'interior contamination')
            rows.append((float(err.max()), int(np.count_nonzero(err)), float(err[np.arange(H),edge].mean())))
        return rows

    results = {}
    for a, b, pad, label in ((True, True, 0, 'current'), (False, True, 0, 'all_trace'),
                             (True, False, 0, 'all_recon'), (False, False, 0, 'both_unmasked'),
                             (True, True, 2, 'trace_pad_2'), (True, True, 6, 'trace_pad_6')):
        rest = sequence(a, b, [24]*97, pad=pad)
        warm = [49]*16
        motion = list(range(48, 16, -1))
        exposed = sequence(a, b, warm+motion+[17]*32, motion=True, pad=pad)
        sweep = exposed[len(warm):len(warm)+len(motion)]
        diagonal = []
        for phase in range(4):
            diagonal.extend(sequence(a, b, warm+motion, phase, motion=True, pad=pad,
                                     sloped=True)[len(warm):])
        first_px = [r[2] for r in sweep]
        results[label] = dict(cold_max=rest[0][0], static_96_max=rest[-1][0],
                              moving_peak=max(r[0] for r in sweep), moving_pixels=sum(r[1] for r in sweep),
                              moving_frames=sum(bool(r[1]) for r in sweep),
                              first_sky_column_mean=float(np.mean(first_px)),
                              first_eight_column_means=first_px[:8], stopped_32_max=exposed[-1][0],
                              sloped_pixels=sum(r[1] for r in diagonal), sloped_peak=max(r[0] for r in diagonal))
    require(results['current']['moving_peak'] > .1 and results['current']['cold_max'] > .1,
            'reassess edge behaviour')
    for name in ('both_unmasked', 'all_trace', 'trace_pad_6'):
        require(all(results[name][key] == 0 for key in ('moving_pixels','cold_max','sloped_pixels')),
                name+' constant overcast control failed')
    return dict(spdx='GPL-3.0-or-later', gpu=gl['get_string'](0x1F01).decode(),
                driver=gl['get_string'](0x1F02).decode(), shaders=hashes, size=[W,H],
                scope='Constant march stub L=0.25, T=0.125 at 2 km. Output L+T over unit sky. Errors relative to 0.375 before tone mapping and AA. No stochastic transparency or world scene.',
                movement='16 frames holding x=49 then x=48..17 one pixel per frame, 0.0625 m camera step, 32 frames parked. Independent cold/static x=24. Sloped cases count 32 moving frames at all four checker phases, edge x+floor(y/2)-8.',
                results=results)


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
        TARGET.write_bytes(text.encode('ascii'))
    print(text, end='')


if __name__ == '__main__':
    main()
