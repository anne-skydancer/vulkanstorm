# SPDX-License-Identifier: GPL-3.0-or-later
"""Same-driver cloud silhouette regression and disocclusion tests.

Windows, repo root, no viewer. Run with --record to replace only the aggregate.
The controlled trace returns constant radiance, transmission and distance. The
trace entry point, reconstruction, far-plane depth test and blended composite
run on the GPU. Use git show at CONTROL for the chapter 51 diagnostic.
"""
import argparse
import ctypes as C
import hashlib
import json
from pathlib import Path
import runpy
import subprocess
from unittest.mock import patch

import numpy as np

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
SOURCE = ROOT/'indra/newview/app_settings/shaders/class1/deferred'
TARGET = HERE.parent/'evidence/cloud-edge-fixed.json'
CONTROL = '765c106648a5373d0c74af71f8ef767a28bd9d19'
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


def source(path, control):
    if control:
        key = CONTROL + ':' + path.relative_to(ROOT).as_posix()
        return subprocess.check_output(['git', 'show', key], cwd=ROOT).decode('utf-8').replace('\r\n', '\n')
    return path.read_text(encoding='utf-8')


def test(gl, W, H, control=False):
    hw, hh = (W + 1)//2, (H + 1)//2
    tw, th = (hw + 1)//2, (hh + 1)//2
    dims = {1:(W, H), 2:(hw, hh), 4:(tw, th)}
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
    enable = fn('glEnable', None, U)
    disable = fn('glDisable', None, U)
    clear = fn('glClear', None, U)
    fn('glDepthMask', None, C.c_ubyte)(0)
    fn('glDepthFunc', None, U)(0x0203)  # LEQUAL at z=1
    fn('glBlendFunc', None, U, U)(1, 0x0302)  # ONE, SRC_ALPHA
    fn('glClearColor', None, F, F, F, F)(1, 1, 1, 1)
    loc = fn('glGetUniformLocation', I, U, C.c_char_p)
    assign = fn('glUniform1i', None, I, I)
    vec = fn('glUniform4f', None, I, F, F, F, F)
    matrix = fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)
    hashes = {}

    def image(scale, fmt=RGBA16F, linear=False):
        name = U()
        new(0x0DE1, 1, C.byref(name))
        storage(name, 1, fmt, *dims[scale])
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
        text = source(path, control)
        hashes[path.name] = hashlib.sha256(text.encode('utf-8')).hexdigest()
        frag = '#version 460 core\n'+text+stub
        return gl['program']([(0x8B31, VERT), (0x8B30, frag)])

    def depth_upload(name, z):
        upload(name, 0, 0, 0, W, H, DEPTH, FLOAT, z.ctypes.data)

    # xy in NDC maps to direction (x,y,1). The inverse swizzle is identical.
    vp = np.eye(4, dtype='f4')[[0, 1, 3, 2]]

    def render(program, fb, scale, i, valid, textures, move=0, previous=vp):
        gl['use'](program)
        target(FB, fb)
        viewport(0, 0, *dims[scale])
        for slot, (key, name) in enumerate(textures.items()):
            where = loc(program, key.encode())
            require(where >= 0, key)
            assign(where, slot)
            bind(slot, name)
        vec(loc(program, b'cv_sizes'), W, H, hw, hh)
        vec(loc(program, b'cv_frame'), i, int(valid), 0, 0)
        vec(loc(program, b'cv_delta'), move, 0, 0, int(valid))
        matrix(loc(program, b'cv_inv_vp'), 1, 0, vp.ctypes.data)
        matrix(loc(program, b'cv_prev_vp'), 1, 0, previous.ctypes.data)
        if scale == 1:
            clear(0x4000)
            enable(0x0B71)
            enable(0x0BE2)
        draw(4, 0, 3)
        if scale == 1:
            disable(0x0B71)
            disable(0x0BE2)

    trace, recon, compose = shader('Trace', CONSTANT), shader('Recon'), shader('Composite')
    actual = image(1, D24)
    fresh, distance = image(4), image(4, R16F)
    first = framebuffer(fresh, distance)
    h = [image(2, linear=True) for _ in range(2)]
    second = [framebuffer(t) for t in h]
    final = framebuffer(image(1))
    attach(final, 0x8D00, actual, 0)
    require(status(final, FB) == 0x8CD5, 'incomplete depth attachment')
    output = np.empty((H, W, 4), dtype='f4')

    rays = np.empty((th, tw, 4), dtype='f4')

    def reconstruct(f, i, move=0, previous=vp):
        render(recon, second[f % 2], 2, i, f > 0,
               {'depthMap': actual, 'cloud_vol_trace': fresh,
                'cloud_vol_tdepth': distance, 'cloud_vol_history': h[1-f % 2]}, move, previous)

    def frame(mask, f, phase, move=0):
        depth_upload(actual, np.where(mask, 1., .5).astype('f4'))
        i = f + phase
        render(trace, first, 4, i, f > 0, {'depthMap': actual})
        read(0, 0, tw, th, RGBA, FLOAT, rays.ctypes.data)
        count = int((rays[..., 3] == .125).sum())
        if not control:
            if mask.all():
                require(count == tw*th, 'missed a full-sky tile')
            if not mask.any():
                require(count == 0, 'traced a hidden tile')
        reconstruct(f, i, move)
        render(compose, final, 1, i, f > 0, {'cloud_vol_history': h[f % 2]})
        read(0, 0, W, H, RGBA, FLOAT, output.ctypes.data)
        require(gl['gl'].glGetError() == 0 and np.isfinite(output).all(), 'GL or readback fault')
        err = np.abs(output[..., :3] - np.where(mask, .375, 1.)[..., None]).max(axis=2)
        require(not np.any(err[~mask]), 'covered an opaque foreground pixel')
        if not control:
            require(not np.any(err), f'{W}x{H} phase {phase} frame {f} at {np.unravel_index(err.argmax(), err.shape)}')
        return float(err.max()), int(np.count_nonzero(err)), count

    def sequence(edges, phase=0, motion=False, sloped=False):
        rows = []
        for f, x in enumerate(edges):
            edge = np.arange(H) // 2 - 8 if sloped else np.zeros(H, dtype=int)
            mask = np.arange(W)[None, :] >= (edge + x)[:, None]
            move = (edges[f-1]-x)*.0000625 if f and motion else 0.
            rows.append(frame(mask, f, phase, move))
        return rows

    def history_taps():
        # Force non-fresh half pixel (5,4) to sample the junction of four
        # history texels. Fresh neighbours span [0,1] so min/max clamping
        # cannot hide a history tap leaking a skipped trace into the result.
        depth_upload(actual, np.ones((H, W), dtype='f4'))
        render(trace, first, 4, 0, False, {'depthMap': actual})
        now = np.array([.25, .25, .25, .125], dtype='f4')
        old = np.array([.75, .75, .75, 1.], dtype='f4')
        samples = np.zeros_like(rays)
        samples[2, 2] = now
        samples[2, 3] = 1.
        upload(fresh, 0, 0, 0, tw, th, RGBA, FLOAT, samples.ctypes.data)
        history = np.empty((hh, hw, 4), dtype='f4')
        previous = vp.copy()
        previous[0, 2] = 1/hw
        previous[1, 2] = 1/hh
        previous = previous.T.copy()
        pixel = np.zeros(4, dtype='f4')
        errors = []
        for pattern in range(16):
            history[...] = old
            for j in range(4):
                if (pattern >> j) & 1:
                    history[4+j//2, 5+j%2] = (0., 0., 0., 1. if control else -1.)
            upload(h[0], 0, 0, 0, hw, hh, RGBA, FLOAT, history.ctypes.data)
            reconstruct(1, 0, previous=previous)
            read(5, 4, 1, 1, RGBA, FLOAT, pixel.ctypes.data)
            expected = old + (now-old)*(pattern.bit_count()/4.)
            errors.append(float(np.abs(pixel-expected).max()))
        require(gl['gl'].glGetError() == 0 and errors[0] == 0, 'valid history changed')
        if not control:
            require(max(errors) <= 1/2048, 'subpixel disocclusion contaminated history')
        return dict(patterns=len(errors), failed=sum(e > 1/2048 for e in errors),
                    worst=max(errors), all_missing=errors[-1])

    # The 4x4 remainder sweep includes a half target with a final singleton
    # row or column and an odd full target where filtered support shifts.
    mask_tests = []
    x, y = np.meshgrid(np.arange(W), np.arange(H))
    masks = [x < 0, x >= 0, x == W-1, y == H-1, x == 0, y == 0,
             (x == W-1) & (y == H-1), (x == 0) & (y == 0),
             (x == W//2) & (y == H//2), (x+y)%2 == 0]
    masks += [((x + i*7 + y*3) % 17) < 1 for i in range(17)]
    for phase in range(4):
        for f, mask in enumerate(masks):
            mask_tests.append(frame(mask, f, phase))
    result = dict(mask_frames=len(mask_tests), mask_pixels=sum(r[1] for r in mask_tests),
                  mask_peak=max(r[0] for r in mask_tests), rays_per_full_sky_frame=tw*th)
    if (W, H) == (64, 32):
        rest = sequence([24]*97)
        warm = [49]*16
        motion = list(range(48, 16, -1))
        exposed = sequence(warm+motion+[17]*32, motion=True)
        sweep = exposed[len(warm):len(warm)+len(motion)]
        diagonal = []
        for phase in range(4):
            diagonal.extend(sequence(warm+motion, phase, motion=True, sloped=True)[len(warm):])
        result.update(cold_max=rest[0][0], static_96_max=rest[-1][0], stopped_32_max=exposed[-1][0],
                      moving_peak=max(r[0] for r in sweep), moving_pixels=sum(r[1] for r in sweep),
                      moving_frames=sum(bool(r[1]) for r in sweep), moving_rays=sum(r[2] for r in sweep),
                      sloped_pixels=sum(r[1] for r in diagonal), sloped_peak=max(r[0] for r in diagonal),
                      sloped_rays=sum(r[2] for r in diagonal), history=history_taps(), shaders=hashes)
        if control:
            require(result['cold_max'] > .1 and result['moving_peak'] > .1 and
                    result['sloped_pixels'] > 0 and result['history']['failed'] > 0,
                    'prior shader defects were not reproduced')
    return result


def compare(gl):
    controls = test(gl, 64, 32, True)
    fixed = test(gl, 64, 32)
    sizes = [(w, h) for w in range(64, 68) for h in range(32, 36)]
    sizes += [(1, 1), (2, 3), (3, 5), (1, 7), (5, 1), (47, 21), (83, 91)]
    extra = [test(gl, w, h) for w, h in sizes[1:]]
    return dict(spdx='GPL-3.0-or-later', gpu=gl['get_string'](0x1F01).decode(),
                driver=gl['get_string'](0x1F02).decode(), prior=CONTROL,
                scope='Constant march stub L=0.25, T=0.125 at 2 km. GL_LEQUAL and ONE,SRC_ALPHA over unit sky. Errors relative to 0.375 before tone mapping and AA. No stochastic transparency or world scene.',
                movement='64x32, 16 frames holding x=49 then x=48..17 one pixel per frame, 0.0625 m camera step, 32 frames parked. Independent cold/static x=24. Sloped cases count 32 moving frames at all four checker phases, edge x+floor(y/2)-8.',
                history='Half-texel shift in both axes. All 16 combinations of missing history taps with varying valid neighbours. Threshold 1/2048 in RGBA16F.',
                mask_coverage='27 masks across four starting phases per size, including full sky, no sky, slits, pinholes, corners and moving diagonal combs.',
                reference=controls, candidate=fixed, candidate_sizes=[f'{w}x{h}' for w, h in sizes],
                candidate_mask_frames=sum(r['mask_frames'] for r in [fixed]+extra),
                candidate_mask_errors=sum(r['mask_pixels'] for r in [fixed]+extra))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    with patch('sys.argv', ['gl_test_context.py']):
        ctx = runpy.run_path(str(ROOT/'scripts/perf/gl_test_context.py'))
    try:
        report = compare(ctx)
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
