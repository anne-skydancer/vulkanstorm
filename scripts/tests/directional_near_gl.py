# SPDX-License-Identifier: GPL-3.0-or-later
"""Near directional sunlight. Run on Windows with NumPy and GL 4.6.

Use the actual util functions, a 2576 square D24 depth map, the .25/256
camera split and a unit sun scale. Model a projected full figure with
articulated limbs, contact, gaps and long diagonals. Compare with
supersampled analytic coverage. The controls deliberately run the same
filter against the former wide fit and also test steep bare ground.
"""
import ctypes as C
from pathlib import Path
import sys

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'perf'))
from slang_gbuffer import (I, P, F, U, ATTACHMENT, FRAMEBUFFER, VERTEX, FRAGMENT,
                           ROOT, D24, FLOAT, fn, program, use, location, run)
from slang_copy import texture

W, H, SIDE = 384, 640, 2576
VERT = """#version 420
void main()
{
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p*2-1, 0, 1);
}
"""
HEADER = """#version 420
uniform mat4 shadow_matrix[1];
uniform vec2 shadow_res;
uniform float shadow_light_size;
uniform int shadow_st_frame;
uniform sampler2D casc;
uniform float slope;
#define SHADOW_FOOTPRINT_M 0.25
#define SHADOW_BIAS_TEXELS 1.
#define SHADOW_NORMAL_OFFSET_TEXELS 1.
#define SHADOW_PLANE_BIAS_MAX_TEXELS 8.
#define SHADOW_GRAD_MAX 10000.
"""
END = """
out float result;
void main()
{
    vec2 p = (gl_FragCoord.xy - vec2(192,320)) / 320.;
    vec3 n = normalize(vec3(0,-slope,1.0));
    result = stCascade(casc, 0, vec3(p, p.y * slope), n, abs(n.y), vec3(0,0,1), stNoise());
}
"""


def compiled(source):
    shared = (ROOT / 'deferred/shadowUtil.glsl').read_text(encoding='utf-8')
    parts = [HEADER, source[source.index('#define ST_RAYS'):source.index('#define ST_SPOT_RADIUS_MAX_M')],
             shared[shared.index('vec3 shadowRow('):shared.index('struct ShadowCascade')],
             source[source.index('float stIGN('):source.index('vec2 stSpotGradient(')],
             source[source.index('vec4 stSunQuad('):source.index('float stCascadeVisibility(')], END]
    return program([(VERTEX, VERT), (FRAGMENT, '\n'.join(parts))])


def mask(x, y, shift):
    x = x - shift
    def segment(a, b, c, d, radius):
        s, t = c-a, d-b
        f = np.clip(((x-a)*s + (y-b)*t) / (s*s+t*t), 0, 1)
        return (x-a-f*s)**2 + (y-b-f*t)**2 <= radius**2
    body = segment(-.03,.22, .02,.58, .168) | segment(.02,.77, .02,.82, .106)
    body |= segment(.015,.57, .025,.77,.058) | segment(-.046,.03, -.03,.29,.135)
    for sign in (-1, 1):
        reach = .41 if sign < 0 else .30
        body |= segment(sign*.14,.55, sign*.25,.26,.048)
        body |= segment(sign*.25,.26, sign*reach,.037,.036)
        body |= segment(sign*.065,.014, sign*.13,-.39,.075)
        body |= segment(sign*.13,-.39, sign*.152,-.806,.046)
        body |= segment(sign*.152,-.806, sign*.214,-.875,.038)
    return body


def check():
    fragment = (ROOT / 'deferred/shadowStochasticUtil.glsl').read_text(encoding='utf-8')
    prog = compiled(fragment)
    use(prog)
    vao, fb = U(), U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glBindVertexArray', None, U)(vao)
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(fb))
    out = texture(0x822e, (W, H))
    depth = texture(D24, (SIDE, SIDE))
    for param in (0x2800, 0x2801):
        fn('glTextureParameteri', None, U, U, I)(depth, param, 0x2600)
    fn('glBindTextureUnit', None, U, U)(0, depth)
    fn('glNamedFramebufferTexture', None, U, U, U, I)(fb, ATTACHMENT, out, 0)
    fn('glBindFramebuffer', None, U, U)(FRAMEBUFFER, fb)
    assert fn('glCheckFramebufferStatus', U, U)(FRAMEBUFFER) == 0x8cd5
    fn('glViewport', None, I, I, I, I)(0, 0, W, H)
    fn('glUniform2f', None, I, F, F)(location(prog, 'shadow_res'), SIDE, SIDE)
    one = fn('glUniform1f', None, I, F)
    one(location(prog, 'shadow_light_size'), 2*np.tan(np.deg2rad(.53)/2)*.08148028)
    draw = fn('glDrawArrays', None, U, I, I)
    seed = location(prog, 'shadow_st_frame')
    frame = fn('glUniform1i', None, I, I)
    read = fn('glGetTextureImage', None, U, I, U, U, I, P)
    clear = fn('glClearTexImage', None, U, I, U, U, P)
    write = fn('glTextureSubImage2D', None, U, I, I, I, I, I, U, U, P)
    def evaluate(radius, shift, slope=0, strip=False):
        pitch = 2*radius/(SIDE-1)
        scale = 1/(SIDE*pitch)
        dz = 1/(3*radius)
        m = (F*16)(scale,0,0,0, 0,scale,0,0, 0,0,-dz,0, .5,.5,.5,1)
        fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)(location(prog, 'shadow_matrix[0]'), 1, 0, m)
        one(location(prog, 'slope'), slope)
        a = (np.arange(-256, 256, dtype=np.float32)+.5)*pitch
        if strip:
            narrow = (a >= 0) & (a < 2*pitch)
            z = np.broadcast_to(.5 - .12*dz*narrow[None, :], (512, 512))
        elif slope:
            z = np.broadcast_to(.5 - a[:, None]*slope*dz, (512,512))
        else:
            z = .5 - dz*mask(a[None,:], a[:,None], shift)*1.5
        raw = np.ascontiguousarray(z, dtype=np.float32)
        clear(depth, 0, 0x1902, FLOAT, C.byref(F(1)))
        write(depth, 0, SIDE//2-256, SIDE//2-256, 512, 512, 0x1902, FLOAT, raw.ctypes.data)
        values = np.empty((8, H, W), dtype=np.float32)
        for i, buf in enumerate(values):
            frame(seed, i)
            draw(4,0,3)
            read(out, 0, 0x1903, FLOAT, buf.nbytes, buf.ctypes.data)
        assert not fn('glGetError', U)()
        return 1 - values
    y, x = np.ogrid[-H//2:H//2, -W//2:W//2]
    stats = []
    for offset in (-.037, -.008, 0., .013, .041):
        expected = np.mean([mask((x+i)/320, (y+j)/320, offset)
                            for i in (.125,.375,.625,.875) for j in (.125,.375,.625,.875)], 0)
        pair = []
        for r in (40., 6.75):
            frames = evaluate(r, offset)
            mean = np.mean(frames, axis=0)
            assert np.min(frames) >= -1e-5 and np.max(frames) <= 1.00001
            assert np.min(mean) < .001 and np.max(mean) > .999
            pair.append(np.mean(np.abs(mean-expected)))
        stats.append(pair)
    print('Five placements, full-silhouette mean absolute visibility error, wide and tight fit',
          np.mean(stats,axis=0))
    assert all(tight < wide*.5 for wide, tight in stats), stats
    for slope in (0.25, 2., 4., 6.):
        dark = evaluate(6.75, 0., slope)
        print('bare ground slope', slope, 'maximum shadow', np.max(dark))
        assert np.max(dark) < 1e-4
    # Vary the projected light radius across the handover. Through 1.25
    # texels the effective disc size is identical, so this isolates rotation.
    pitch = 13.5 / (SIDE-1)
    variation = {}
    for radius in (0., .3, .75, .9, 1., 1.15, 1.25, 2.):
        one(location(prog, 'shadow_light_size'), 2*radius*pitch/4.)
        frames = evaluate(6.75, .013)
        mean = frames.mean(axis=0)
        edge = (mean > .02) & (mean < .98)
        assert np.isfinite(frames).all() and np.count_nonzero(edge) > 5000
        variation[radius] = float(np.sqrt(np.mean(np.diff(frames[:, edge], axis=0)**2)))
        # A two-texel-wide occluder 12 cm above the receiver guards
        # against a wider kernel letting light through contact shadows.
        center = evaluate(6.75, 0., strip=True)[:, :, W//2+1]
        assert np.mean(center) > .90 and np.min(center) > .85, radius
    print('Edge RMS change by projected disc radius', variation)
    assert 0. < variation[1.25] and max(variation[r] for r in (0., .3, .75)) < .5*variation[1.25]
    assert variation[.75] < variation[1.] < variation[1.25]
    print('PASS full silhouette, separate legs and heels, near ground and grazing sun')


if __name__ == '__main__':
    run(check)
