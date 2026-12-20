# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise transparent edge measurement and temporal resolve on a GL 4.6 driver.

Windows, repo root, no viewer. Run with --record to replace the Chapter 55 aggregate.
Chapter 51's unmodified shaders from Git are the negative control.
"""
import argparse
import ctypes as C
import hashlib
import json
from pathlib import Path
import re
import runpy
import subprocess
from unittest.mock import patch

import numpy as np

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
SOURCE = ROOT/'indra/newview/app_settings/shaders/class1/deferred'
GENERATED = HERE/'generated/alpha_measure.inl'
TARGET = HERE.parent/'evidence/transparent-edges.json'
BEFORE = '95ee91a4720b4a3b20a05b72dfaf7f7176f2b32b'
FILES = ('alphaStochasticCurrentF.glsl', 'alphaStochasticResolveF.glsl', 'stochasticResolveUtilF.glsl')
W, H, X = 64, 32, 32
U, I, P, F = C.c_uint, C.c_int, C.c_void_p, C.c_float
FB, COLOR, FLOAT, RGBA = 0x8D40, 0x8CE0, 0x1406, 0x1908
RGBA16F, RG16F, RG, RED, R8, D24, DEPTH = 0x881A, 0x822F, 0x8227, 0x1903, 0x8229, 0x81A6, 0x1902
VERT = """#version 460 core
void main() {
    vec2 p=vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position=vec4(p*2.-1.,1.,1.);
}"""

# Eight independent D24 lanes. For the right half a red half-opacity
# pane covers four depth lanes, leaving four to the blue pane behind.
# The front accumulates everywhere, the back on those last four lanes.
SEED = """#version 460 core
layout(location=0) out vec4 accum;
layout(location=1) out vec2 throughGlow;
layout(binding=3) uniform sampler2D opaque;
uniform int outside;
uniform float back;
void main() {
    ivec2 px=ivec2(gl_FragCoord.xy);
    float wall=texelFetch(opaque,px,0).r;
    gl_FragDepth=wall;
    accum=vec4(0);
    throughGlow=vec2(1,0);
    if (px.x < textureSize(opaque,0).x/2) {
        if (outside==1) throughGlow.y=0.5;
        if (outside==2 || outside==3 || outside==4) {
            accum=vec4(.001);
            throughGlow.x=.999;
            if (gl_SampleID==7 && outside==3) gl_FragDepth=.984375;
            if (gl_SampleID==7 && outside==4) gl_FragDepth=.99998;
        }
        // Uncovered lanes can get different depths from the opaque gradient.
        if (outside==5 && gl_SampleID==7) gl_FragDepth=.984375;
        return;
    }
    bool rear=gl_SampleID>=4;
    accum=vec4(.5,0,rear?.5:0.,rear?1.:.5);
    throughGlow.x=.25;
    if (back>0) gl_FragDepth=rear?back:.9375;
}
"""


def require(ok, message):
    if not ok:
        raise AssertionError(message)


def sources(commit=None):
    def read(path):
        if not commit:
            return path.read_bytes()
        return subprocess.check_output(['git', 'show', commit+':'+path.relative_to(ROOT).as_posix()], cwd=ROOT)
    return {f: read(SOURCE/f) for f in FILES}


class Trial:
    def __init__(self, gl):
        self.gl = gl
        fn = gl['fn']
        vao = U()
        fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
        fn('glBindVertexArray', None, U)(vao)
        fn('glViewport', None, I, I, I, I)(0, 0, W, H)
        self.use = gl['use']
        self.draw = fn('glDrawArrays', None, U, I, I)
        self.bind = fn('glBindTextureUnit', None, U, U)
        self.target = fn('glBindFramebuffer', None, U, U)
        self.location = fn('glGetUniformLocation', I, U, C.c_char_p)
        self.assign = fn('glUniform1i', None, I, I)
        self.scalar = fn('glUniform1f', None, I, F)
        self.matrix = fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)
        self.upload = fn('glTextureSubImage2D', None, U, I, I, I, I, I, U, U, P)
        self.read = fn('glGetTextureImage', None, U, I, U, U, I, P)
        self.enable = fn('glEnable', None, U)
        self.disable = fn('glDisable', None, U)
        fn('glDepthFunc', None, U)(0x0207)  # ALWAYS

        def texture(fmt, ms=False):
            name = U()
            fn('glCreateTextures', None, U, I, P)(0x9100 if ms else 0x0DE1, 1, C.byref(name))
            if ms:
                fn('glTextureStorage2DMultisample', None, U, I, U, I, I, C.c_ubyte)(name, 8, fmt, W, H, 1)
            else:
                fn('glTextureStorage2D', None, U, I, U, I, I)(name, 1, fmt, W, H)
            return name.value

        def framebuffer(colors, depth=None):
            fb = U()
            fn('glCreateFramebuffers', None, I, P)(1, C.byref(fb))
            attach = fn('glNamedFramebufferTexture', None, U, U, U, I)
            for i, tex in enumerate(colors):
                attach(fb, COLOR+i, tex, 0)
            if depth:
                attach(fb, 0x8D00, depth, 0)
            n = len(colors)
            fn('glNamedFramebufferDrawBuffers', None, U, I, P)(fb, n, (U*n)(*range(COLOR, COLOR+n)))
            require(fn('glCheckNamedFramebufferStatus', U, U, U)(fb, FB)==0x8CD5, 'incomplete framebuffer')
            return fb.value

        self.accum, self.trans, self.depth = (texture(f, True) for f in (RGBA16F, RG16F, D24))
        self.opaque = texture(D24)
        self.cur, self.aux, self.mask = (texture(f) for f in (RGBA16F, RGBA16F, R8))
        self.hist, self.extra, self.out, self.info = (texture(f) for f in (RGBA16F, RG16F)*2)
        self.lanes = framebuffer([self.accum, self.trans], self.depth)
        self.current = framebuffer([self.cur, self.aux, self.mask])
        self.result = framebuffer([self.out, self.info])
        self.seed = self.program(VERT, SEED)

    def program(self, vertex, *fragment):
        return self.gl['program']([(0x8B31, vertex)] + [(0x8B30, f) for f in fragment])

    def loc(self, program, uniform):
        loc = self.location(program, uniform.encode())
        require(loc>=0, 'missing '+uniform)
        return loc

    def install(self, shaders, generated=False):
        current, resolve, util = ['#version 460 core\n'+shaders[name].decode() for name in FILES]
        if generated:
            vert, frag = re.findall(r'R"GLSL\((.*?)\)GLSL"', GENERATED.read_text(encoding='utf-8'), re.S)
            self.measure = self.program(vert, frag)
        else:
            self.measure = self.program(VERT, current)
            self.use(self.measure)
            for k, key in enumerate(('alpha_st_accum','alpha_st_trans','alpha_st_depth','depthMap')):
                self.assign(self.loc(self.measure, key), k)
            for key in ('st_samples_hw','st_samples'):
                self.assign(self.loc(self.measure, key), 8)
        self.resolve = self.program(VERT, resolve, util)
        self.use(self.resolve)
        for k, key in enumerate(('current','aux','history','extra','mask')):
            self.assign(self.loc(self.resolve, 'alpha_st_'+key), k)
        self.scalar(self.loc(self.resolve, 'stoch_weight'), .125)

    def put(self, tex, data):
        data = np.ascontiguousarray(data, dtype='f4')
        fmt = DEPTH if tex==self.opaque else {4:RGBA, 2:RG, 1:RED}[data.shape[2]]
        self.upload(tex, 0, 0, 0, W, H, fmt, FLOAT, data.ctypes.data)

    def get(self, tex, channels):
        data = np.empty((H, W, channels), dtype='f4')
        self.read(tex, 0, {4:RGBA, 2:RG, 1:RED}[channels], FLOAT, data.nbytes, data.ctypes.data)
        require(self.gl['gl'].glGetError()==0, 'GL error')
        return data

    def scene(self, neighbour_z=1., outside=0, back=.9384765625):
        opaque = np.full((H, W, 1), 1. if back else .9453125, dtype='f4')
        opaque[:, :X] = neighbour_z
        self.put(self.opaque, opaque)
        self.target(FB, self.lanes)
        self.bind(3, self.opaque)
        self.use(self.seed)
        self.assign(self.loc(self.seed, 'outside'), outside)
        self.scalar(self.loc(self.seed, 'back'), back)
        self.enable(0x0B71)
        self.draw(4, 0, 3)
        self.disable(0x0B71)
        self.target(FB, self.current)
        self.use(self.measure)
        for i, tex in enumerate((self.accum, self.trans, self.depth, self.opaque)):
            self.bind(i, tex)
        self.draw(4, 0, 3)

    def blend(self, slide, *, override=None, valid=True, alpha=.75, red=.45):
        history = np.zeros((H, W, 4), dtype='f4')
        history[:, X:] = (red, 0, .30, .75)
        self.put(self.hist, history)
        extra = np.zeros((H, W, 2), dtype='f4')
        extra[:, X:, 0] = alpha
        self.put(self.extra, extra)
        self.target(FB, self.result)
        self.use(self.resolve)
        for i, tex in enumerate((self.cur, self.aux, self.hist, self.extra, self.mask)):
            self.bind(i, tex)
        # Displacement is slide at .9375, 63/64 of slide at .9384765625,
        # 1/4 at .984375 and zero at sky.
        m = np.eye(4, dtype='f4')
        m[0, 2] = -slide*16/W
        m[0, 3] = -m[0, 2]
        if override is not None:
            m = override
        self.matrix(self.loc(self.resolve, 'stoch_reproj'), 1, 0, m.T.copy().ctypes.data_as(P))
        self.assign(self.loc(self.resolve, 'stoch_history_valid'), int(valid))
        self.draw(4, 0, 3)
        color, info = self.get(self.out, 4), self.get(self.info, 2)
        require(np.isfinite(info).all() and np.isfinite(color).all(), 'non-finite history')
        require(np.all(info[:, X:X+2, 0]==.75), 'total changed')
        return np.concatenate([color, info], axis=2)


def edges(trial, fixed):
    rows = []
    for slide in (0., .25, .5, .75, 1.):
        outputs = []
        for surface in (.9453125, 1.):
            trial.scene(surface)
            aux = trial.get(trial.aux, 4)
            require(np.all(aux[:, :X, 3]==(0 if fixed else 1.-surface)), 'empty far depth')
            require(np.all(trial.get(trial.mask, 1)[:, :X]==0), 'empty mask')
            image = trial.blend(slide)
            require(np.all(image[:, :X, :5]==0) and np.all(image[:, :X, 5]==1), 'empty history')
            require(np.all(image[:, X+1, 5]==0), 'interior lost history')
            require(np.all(image[:, X]==image[0, X]), 'edge row mismatch')
            outputs.append(image)
        wall, sky = outputs
        require(np.all(wall[:, X, 5]==0), 'unexpected rejection at wall')
        if fixed:
            require(np.array_equal(wall, sky), 'opaque neighbour altered transparent resolve')
        else:
            require(sky[0, X, 5]==np.clip((slide-.25)*2, 0., 1.), 'Chapter 51 no longer reproduced')
        rows.append(dict(near_shift_px=slide, wall_left_out=float(wall[0, X, 5]),
                         sky_left_out=float(sky[0, X, 5]), wall_red=float(wall[0, X, 0]),
                         sky_red=float(sky[0, X, 0]), changed_pixels=int(np.any(wall!=sky, axis=2).sum())))
    return rows


def guards(trial):
    def rejected(image):
        require(np.all(image[:, X]==(.5,0,.25,.75,.75,1)), 'old colour leaked into current')

    trial.scene()
    reference = trial.blend(1.)
    require(reference[0, X, 0]<.5, 'history had no effect')
    for neighbour, label in [(1,'glow'), (2,'faint without depth'), (5,'empty gradient')]:
        trial.scene(outside=neighbour)
        aux = trial.get(trial.aux, 4)
        mask = trial.get(trial.mask, 1)
        require(np.all(mask[:, :X]==(neighbour!=5)), label+' draw mask')
        require(np.all((aux[:, :X, 3]>0)==(neighbour==5)), label+' depth')
        require(np.array_equal(trial.blend(1.)[:, X], reference[:, X]), label+' rejected history')
    # A real second layer can win just one depth sample next door.
    for neighbour in (3, 4):
        trial.scene(outside=neighbour)
        require(np.all(trial.get(trial.aux, 4)[:, :X, 3]>0), 'lost faint depth winner')
        out = trial.blend(1.)
        rejected(out)
        require(np.all(out[:, X+1, 5]==0), 'neighbour depth spread past the 3x3')
    # A genuine far plane at .984375 moves only a quarter as far as
    # the near one, so one pixel of near motion is .75 px of parallax.
    trial.scene(back=.984375)
    parallax = []
    for near, expected in ((0.,0.), (.5,.25), (1.,1.)):
        image = trial.blend(near)
        left = float(image[0, X, 5])
        require(abs(left-expected)<.002, 'real second layer rejection')
        if expected==1.:
            rejected(image)
        parallax.append(dict(relative_px=.75*near, left_out=left))
    trial.scene(back=0.)
    require(np.all(trial.get(trial.aux, 4)[:, X:, 3]==0), 'no-winner centre')
    rejected(trial.blend(0.))

    trial.scene()
    clamp = trial.blend(0., red=0.)
    require(clamp[0, X, 0]==.0625 and clamp[0, X+1, 0]>.4, 'empty colour left the clamp')
    # .5 px in the other direction partially uncovers the previous background.
    rejected(trial.blend(-.5))
    rejected(trial.blend(0., valid=False))
    rejected(trial.blend(0., alpha=.65))
    rejected(trial.blend(0., alpha=np.nan))
    rejected(trial.blend(0., red=np.nan))
    rejected(trial.blend(0., red=np.inf))
    rejected(trial.blend(W))
    for value in (-1., 0., np.nan):
        m = np.eye(4, dtype='f4')
        m[3,3] = value
        rejected(trial.blend(0., override=m))

    trial.scene(outside=3)
    # Start with a contributing far neighbour, then corrupt only that
    # tap's depth interval or colour. The other neighbours stay valid.
    aux = trial.get(trial.aux, 4)
    for near, far in ((1., 0.), (1., -.1), (1., np.nan), (np.inf, .015625),
                      (.01, .015625), (1.1, .015625)):
        damaged = aux.copy()
        damaged[:, X-1, 2:] = (near, far)
        trial.put(trial.aux, damaged)
        require(np.array_equal(trial.blend(1.)[:, X], reference[:, X]), 'invalid depth tap')
    trial.put(trial.aux, aux)
    # Corrupt an inactive texel. Its own output must be cleared, and
    # nearby panes must reject its stale depth and non-finite colour.
    mask = trial.get(trial.mask, 1)
    mask[:, X-1] = 0
    trial.put(trial.mask, mask)
    cur = trial.get(trial.cur, 4)
    cur[:, X-1, 0] = np.nan
    trial.put(trial.cur, cur)
    require(np.array_equal(trial.blend(1.)[:, X], reference[:, X]), 'invalid colour tap')
    return dict(real_layer=parallax, ignored=['glow only','faint no-winner','empty gradient','invalid taps'],
                rejected=['faint single-sample depth at .984375 and .99998','centre without a depth winner',
                          'disocclusion','history reset','alpha change','non-finite history',
                          'off-screen, behind-camera and invalid projections'],
                clamp_edge_red=float(clamp[0, X, 0]), clamp_inside_red=float(clamp[0, X+1, 0]))


def test(gl):
    before, current = sources(BEFORE), sources()
    require(before[FILES[2]]==current[FILES[2]], 'shared shadow utility changed')
    trial = Trial(gl)
    trial.install(before)
    control = edges(trial, False)
    trial.install(current)
    corrected = edges(trial, True)
    checks = guards(trial)
    trial.install(current, generated=True)
    require(edges(trial, True)==corrected and guards(trial)==checks, 'Slang path mismatch')
    hashes = lambda files: {name: hashlib.sha256(data).hexdigest() for name,data in files.items()}
    return dict(spdx='GPL-3.0-or-later', gpu=gl['get_string'](0x1F01).decode(),
                driver=gl['get_string'](0x1F02).decode(), size=[W,H], samples=8,
                negative_control=BEFORE, original=hashes(before), current=hashes(current),
                generated_sha256=hashlib.sha256(GENERATED.read_bytes()).hexdigest(),
                scope='Seeded D24 samples and previous history. Live measurement and resolve, before smoothing. '
                      'The near pane is at .9375, the back pane at .9384765625 or .984375 for parallax. '
                      'Only the empty neighbour depth changes between wall and sky. Camera translation only.',
                before=control, corrected=corrected, guards=checks, matched_slang_controls=True)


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
