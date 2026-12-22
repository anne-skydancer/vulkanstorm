# SPDX-License-Identifier: GPL-3.0-or-later
"""Pair the original and Slang stochastic alpha programs, including real MSAA and R32UI images."""
import ctypes as C
import math
from pathlib import Path
from random import Random
import re

from renderer_ui_gl import (ATTACHMENT, F, FLOAT, FRAGMENT, FRAMEBUFFER, I, P, RGBA, RGBA32F,
                            U, VERTEX, bind_geometry, equal, fn, geometry, interface, program, run)
from shaders import post


SIZE = W, H = 127, 71
N = W * H
D24, R8, R32UI, RG16F, RGBA16F = 0x81A6, 0x8229, 0x8236, 0x822F, 0x881A
ORIGINAL = post.CLASS1 / 'deferred'
FULLSCREEN = 'postDeferredNoTCV'
STOCHASTIC = 'alphaStochastic'
RESOLVE = 'stochasticResolveUtilF'
MASK = """#version 420
uniform sampler2D values;
int alpha_stochastic_mask(float a);
layout(location=0) out vec4 result;
void main() {
    float a=texelFetch(values, ivec2(gl_FragCoord.xy), 0).r;
    result=vec4(float(alpha_stochastic_mask(a)), 0, 0, 1);
}
"""
DEPTH = """#version 460
uniform sampler2DMS expanded;
uniform int lane;
layout(location=0) out vec4 result;
void main() {
    ivec2 pixel=ivec2(gl_FragCoord.xy);
    result=vec4(0);
    for (int i=0; i<4 && i+lane<textureSamples(expanded); ++i)
        result[i]=texelFetch(expanded,pixel,i+lane).r;
}
"""


def samples_source():
    # Reuse the existing HDR, NaN, infinity and partial-coverage controls
    # without importing the separate WGL/NumPy fixture on Linux.
    import ast
    fixture = Path(__file__).with_name('alpha_measure_gl.py')
    return next(ast.literal_eval(node.value) for node in ast.parse(fixture.read_text(encoding='utf-8')).body
                if isinstance(node, ast.Assign) and getattr(node.targets[0], 'id', '') == 'LANES')


def source(stage, generated, motion=False, flags=()):
    if generated and stage in post.STAGES | post.LIBRARIES:
        text = (post.OUTPUT / (stage + '.glsl')).read_text(encoding='utf-8')
    else:
        path = post.CLASS1 / post.FOLDERS.get(stage, 'deferred') / (stage + '.glsl')
        text = '#version 420\n' + path.read_text(encoding='utf-8')
    version = '#version 460\n' if generated else '#version 420\n'
    defines = ''.join('#define ' + flag + ' 1\n' for flag in flags)
    if motion:
        defines += '#define ALPHA_MOTION 1\n'
    if stage == 'luminanceF' and not generated:
        defines += ('#define GET_GBUFFER_FLAG(data, flag) (abs(data-flag)<0.1)\n'
                    '#define GBUFFER_FLAG_SKIP_ATMOS 0.0\n#define GBUFFER_FLAG_HAS_HDRI 1.0\n')
    return text.replace(version, version + defines, 1)


def pair(stage, motion=False):
    programs = []
    for generated in (False, True):
        pieces = [(VERTEX, source(FULLSCREEN, generated))]
        if stage == 'coverage':
            pieces += [(FRAGMENT, source(name, generated)) for name in ('alphaStochasticF', 'stochasticSampleF')]
            pieces.append((FRAGMENT, MASK))
        else:
            pieces.append((FRAGMENT, source(STOCHASTIC + stage + 'F', generated, motion)))
            if stage in ('Composite', 'Resolve'):
                pieces.append((FRAGMENT, source(RESOLVE, generated)))
        programs.append(program(pieces))
    old, new = map(interface, programs)
    assert old == new, (stage, old.items() ^ new.items())
    return programs


def image(fmt, data=None, lanes=0, size=SIZE):
    handle = U()
    fn('glCreateTextures', None, U, I, P)(0x9100 if lanes else 0x0DE1, 1, C.byref(handle))
    if lanes:
        fn('glTextureStorage2DMultisample', None, U, I, U, I, I, C.c_ubyte)(handle, lanes, fmt, *size, 1)
    else:
        fn('glTextureStorage2D', None, U, I, U, I, I)(handle, 1, fmt, *size)
        for field in (0x2800, 0x2801):
            fn('glTextureParameteri', None, U, U, I)(handle, field, 0x2600)
    if data is not None:
        kind = U if fmt == R32UI else F
        layout = {R32UI: 0x8D94, D24: 0x1902, R8: 0x1903, RG16F: 0x8227}.get(fmt, RGBA)
        assert len(data) == math.prod(size) * {RGBA32F: 4, RGBA16F: 4, RG16F: 2}.get(fmt, 1)
        fn('glTextureSubImage2D', None, U, I, I, I, I, I, U, U, P)(
            handle, 0, 0, 0, *size, layout, 0x1405 if kind == U else FLOAT, (kind * len(data))(*data))
    return handle.value


def framebuffer(colors, depth=None):
    obj = U()
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(obj))
    attach = fn('glNamedFramebufferTexture', None, U, U, U, I)
    slots = (U * len(colors))(*(ATTACHMENT + i for i in range(len(colors))))
    for slot, handle in zip(slots, colors):
        attach(obj, slot, handle, 0)
    if depth:
        attach(obj, 0x8D00, depth, 0)
    fn('glNamedFramebufferDrawBuffers', None, U, I, P)(obj, len(colors), slots)
    if not colors:
        fn('glNamedFramebufferReadBuffer', None, U, U)(obj, 0)
    assert fn('glCheckNamedFramebufferStatus', U, U, U)(obj, FRAMEBUFFER) == 0x8CD5
    return obj, len(colors), bool(depth)


def draw(shader, vao, target, textures, params, capture=True):
    bind_geometry(shader, vao)
    fn('glUseProgram', None, U)(shader)
    loc = fn('glGetUniformLocation', I, U, C.c_char_p)
    for unit, (name, tex) in enumerate(textures.items()):
        fn('glBindTextureUnit', None, U, U)(unit, tex)
        fn('glUniform1i', None, I, I)(loc(shader, name.encode()), unit)
    for name, value in params.items():
        slot = loc(shader, name.encode())
        if isinstance(value, tuple) and len(value) < 5:
            fn(f'glUniform{len(value)}fv', None, I, I, P)(slot, 1, (F * len(value))(*value))
        elif isinstance(value, tuple):
            fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)(slot, 1, 0, (F * 16)(*value))
        elif isinstance(value, float):
            fn('glUniform1f', None, I, F)(slot, value)
        else:
            fn('glUniform1i', None, I, I)(slot, value)
    fbo, count, depth = target
    fn('glBindFramebuffer', None, U, U)(FRAMEBUFFER, fbo)
    fn('glEnable' if depth else 'glDisable', None, U)(0x0B71)
    fn('glDepthFunc', None, U)(0x0207)
    for i in range(count):
        fn('glClearBufferfv', None, U, I, P)(0x1800, i, (F * 4)(-2, -2, -2, -2))
    fn('glDrawArrays', None, U, I, I)(4, 0, 6)
    result = []
    if capture:
        for i in range(count):
            pixels = (F * (4 * N))()
            fn('glReadBuffer', None, U)(ATTACHMENT + i)
            fn('glReadPixels', None, I, I, I, I, U, U, P)(0, 0, W, H, RGBA, FLOAT, pixels)
            result.append(bytes(pixels))
        if depth:
            z = (F * N)()
            fn('glReadPixels', None, I, I, I, I, U, U, P)(0, 0, W, H, 0x1902, FLOAT, z)
            result.append(bytes(z))
    error = fn('glGetError', U)()
    assert not error, (shader, hex(error))
    return result


def check(a, b, label):
    assert a and len(a) == len(b)
    for i, (x, y) in enumerate(zip(a, b)):
        equal(x, y, (label, i))
        assert all(map(math.isfinite, memoryview(x).cast('f'))), (label, 'nonfinite')


def exercise(vao, lanes):
    rng = Random(134)
    vs = source(FULLSCREEN, False)
    screen = framebuffer([image(RGBA32F)])
    reads = program([(VERTEX, vs), (FRAGMENT, DEPTH)])
    depth = image(D24, [1 if i % W < 4 else (0.25 if i % W < 60 else 0.6) +
                        0.001234 * (i % W) + 0.00234 * (i // W) for i in range(N)])
    expanded = image(D24, lanes=lanes)
    depth_pass = framebuffer([], expanded)
    depths = []
    for shader in pair('Expand'):
        draw(shader, vao, depth_pass, {'depthMap': depth}, {}, False)
        depths.append([draw(reads, vao, screen, {'expanded': expanded}, {'lane': start})[0]
                       for start in range(0, lanes, 4)])
    check(*depths, 'D24 per-sample expansion')
    d = memoryview(depths[0][0]).cast('f')
    assert d[0] == 1 and d[40] != d[41] and d[40] < 0.5

    opacity = [float('nan'), float('inf'), -1, 0, 0.5, 1] + [rng.random() for _ in range(N-6)]
    values = image(RGBA32F, [v for a in opacity for v in (a, 0, 0, 0)])
    table = [rng.getrandbits(8 if i < 2048 * 9 else 12) for i in range(2048 * 11)]
    masks = image(R32UI, table, size=(2048, 11))
    coverage = pair('coverage')
    results = []
    for mode, frame in ((1, 0), (2, 0), (2, 47), (3, 5)):
        params = dict(st_mode=mode, st_frame=frame, st_seed=-40001, st_min_alpha=0.5, st_samples_hw=lanes, st_samples=8)
        output = [draw(p, vao, screen, dict(values=values, stoch_masks=masks), params) for p in coverage]
        check(*output, ('coverage', mode, frame))
        results.append(output[0][0])
    assert len(set(results)) == 4
    mask = memoryview(results[-1]).cast('f')
    assert list(mask[:24:4]) == [-2, -2, -2, -2, -1, -1]

    accum, trans, z = [image(fmt, lanes=lanes) for fmt in (RGBA16F, RG16F, D24)]
    write = program([(VERTEX, vs), (FRAGMENT, samples_source())])
    draw(write, vao, framebuffer([accum, trans], z), {}, dict(width=W), False)
    sample_data = dict(alpha_st_accum=accum, alpha_st_trans=trans)
    current = pair('Current')
    measured = framebuffer([image(fmt) for fmt in (RGBA16F, RGBA16F, R8)])
    for total in (lanes, 8, 16):
        measures = [draw(p, vao, measured, dict(sample_data, alpha_st_depth=z, depthMap=depth),
                         dict(st_samples_hw=lanes, st_samples=total)) for p in current]
        check(*measures, ('measurement', total))

    color = image(RGBA16F, [v for i in range(N) for v in (rng.random(), rng.random(), 1, .5)])
    history = image(RGBA16F, [v for i in range(N) for v in (rng.random(), rng.random(), .96, .5)])
    aux = image(RGBA16F, [v for i in range(N) for v in (0 if i % 23 == 0 else .12, .5, .82, .42)])
    extra = image(RG16F, [v for i in range(N) for v in (.509 if i % 9 else .8, rng.random())])
    mask = image(R8, [i % 19 != 0 for i in range(N)])
    temporal = dict(alpha_st_history=history, alpha_st_aux=aux, alpha_st_extra=extra, alpha_st_mask=mask)
    params = dict(stoch_weight=.125, st_samples_hw=lanes, st_samples=8)
    composite = pair('Composite')
    results = []
    for active, glow in ((0, 0), (0, 1), (1, 0), (1, 1)):
        blended = [draw(p, vao, screen, temporal | sample_data,
                        dict(params, st_glow=glow, st_temporal=active)) for p in composite]
        check(*blended, ('composite', active, glow))
        results.append(blended[0][0])
    assert len(set(results)) == 4

    layers = framebuffer([image(RGBA16F), image(RG16F)])
    camera = pair('Resolve')
    surface = pair('Resolve', True)
    temporal['alpha_st_current'] = color
    draws = []
    for valid, x, y, shear in ((0, 0, 0, 0), (1, 0, 0, 0), (1, .34, -.5, .008), (1, -.4, .45, .05)):
        reproj = (1, 0, 0, 0, 0, 1, 0, 0, shear, 0, 1, 0, x * 2 / W, y * 2 / H, 0, 1)
        options = dict(stoch_weight=.125, stoch_history_valid=valid, stoch_reproj=reproj)
        result = [draw(p, vao, layers, temporal, options) for p in camera]
        check(*result, ('camera', valid, x, y, shear))
        draws.append(result[0][0])
    assert draws[1] != draws[0] and draws[2] != draws[0] and draws[3] == draws[0]

    def packed(delta):
        return ((32768 - delta) << 16) | (32768 + delta)

    opaque = image(D24, [.75] * N)
    previous_z = image(D24, [.75 if i % 71 else .5 for i in range(N)])
    textures = dict(temporal, depthMap=opaque, sceneDepth=previous_z)
    inputs = ([packed(128)] * N, [packed(-365)] * N, [0x100003] * N,
              [0x100003 if i % 103 else 0x200001 for i in range(N)])
    for binding, data in enumerate(inputs, 1):
        tex = image(R32UI, data)
        fn('glBindImageTexture', None, U, U, I, C.c_ubyte, I, U, U)(binding, tex, 0, 0, 0, 0x88B8, R32UI)
    for enabled in (0, 1):
        options = dict(stoch_weight=.125, stoch_history_valid=1, motionHistory=enabled)
        result = [draw(p, vao, layers, textures, options) for p in surface]
        check(*result, ('surface', enabled))
        assert (result[0][0] != draws[0]) == bool(enabled)
    print(f'PASS per-lane D24, coverage, measurement, composite, camera and motion. {N} pixels, {lanes} lanes')


COLOR_TEST = """#version 420
uniform sampler2D diffuseRect;
in vec2 vary_fragcoord;
vec3 srgb_to_linear(vec3);
vec4 srgb_to_linear4(vec4);
vec3 linear_to_srgb(vec3);
vec3 linear_to_srgb_unclamped(vec3);
vec3 ColorFromRadiance(vec3);
vec3 rgb2hsv(vec3);
vec3 hsv2rgb(vec3);
vec3 inv_toneMapACES_Hill(vec3);
layout(location=0) out vec4 result[7];
void main() {
    vec4 c = texture(diffuseRect, vary_fragcoord);
    result[0] = vec4(srgb_to_linear(c.rgb), 1);
    result[1] = srgb_to_linear4(c);
    result[2] = vec4(linear_to_srgb(c.rgb), 1);
    result[3] = vec4(linear_to_srgb_unclamped(c.rgb), 1);
    result[4] = vec4(ColorFromRadiance(c.rgb), 1);
    result[5] = vec4(hsv2rgb(rgb2hsv(c.rgb)), 1);
    result[6] = vec4(inv_toneMapACES_Hill(vec3(.25)+c.rgb*.1), 1);
}
"""


def display_pair(stage, flags):
    pair = []
    for generated in (False, True):
        vertex = 'exoPostBaseV' if post.FOLDERS.get(stage) == 'post' else FULLSCREEN
        if stage == 'postDeferredV':
            vertex = stage
            frag = ('#version 420\nin vec2 vary_fragcoord; in vec2 vary_tc; out vec4 c;'
                    '\nvoid main(){c=vec4(vary_fragcoord,vary_tc);}')
        elif stage == 'srgbF':
            frag = COLOR_TEST
        else:
            frag = source(stage, generated, flags=flags)
        parts = [(VERTEX, source(vertex, generated)), (FRAGMENT, frag)]
        for lib in (('srgbF',) if stage == 'srgbF' else post.display_libraries(stage)):
            parts.append((FRAGMENT, source(lib, generated)))
        if stage in ('postDeferredF', 'postDeferredNoDoFF'):
            helper = source('deferredUtil', False)
            clamp = re.search(r'^vec3 clampHDRRange\(.*?^\}', helper, re.S | re.M)
            assert clamp
            parts.append((FRAGMENT, '#version 420\n' + clamp[0]))
        pair.append(program(parts))
    old, new = map(interface, pair)
    assert old == new, (stage, old.items() ^ new.items())
    return pair


def display(vao):
    rng = Random(948)
    hdr = [v for i in range(N) for v in (rng.random() * 1.5, rng.random(), rng.random() * 4, rng.random())]
    hdr[0:12] = [0, .0031308, .04045, 0, 1, 1, 1, 1, .6, .6, .6, .6]
    samplers = dict(diffuseRect=image(RGBA32F, hdr), lightMap=image(RGBA16F, hdr),
                    normalMap=image(RGBA16F, hdr), depthMap=image(D24, [rng.random() for _ in range(N)]),
                    emissiveRect=image(RGBA16F, hdr), exposureMap=image(RGBA16F, hdr))
    base = dict(screen_res=(W, H), tc_scale=(.6, .43), vignette=(.7, .8, 1.4),
                frame_rect=(.1, .16, .95, .88), border_color=(.4, .9, .8), border_thickness=1.5,
                exposure=1.32, tonemap_mix=.82, gamma=1.45, diffuse_luminance_scale=.34,
                dynamic_exposure_params=(1.68, .71, .98, .5), dynamic_exposure_params2=(0, 0, 0, .45),
                dt=.04, mipLevel=0., max_cof=4.2, res_scale=.47, dof_width=.43, dof_height=.44,
                inv_proj=(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, .5, 0, 0, 0, -1.5, 1),
                focal_distance=-1.42, blur_constant=.17, tan_pixel_angle=.015, magnification=1.2)
    target = framebuffer([image(RGBA32F)], image(D24))
    color = framebuffer([image(RGBA32F) for _ in range(7)])
    cases = 0
    for stage in ['srgbF'] + [name for name, module in post.STAGES.items() if module in ('display', 'focus')]:
        for flags in post.FLAGS.get(stage, ((),)):
            pair = display_pair(stage, flags)
            for mode in ((0, 1, 2) if stage == 'postDeferredTonemap' and 'NO_POST' not in flags else (0,)):
                params = dict(base, tonemap_type=mode)
                result = [draw(p, vao, color if stage == 'srgbF' else target, samplers, params) for p in pair]
                check(*result, (stage, flags, mode))
                cases += 1
    print(f'PASS {cases} postprocessing pairs including colour transfer, exposure, tonemapping and focus')


def compare():
    version = fn('glGetString', C.c_char_p, U)
    print(version(0x1F02).decode(), version(0x1F01).decode(), flush=True)
    assert version(0x1F02).startswith(b'4.6')
    caps = []
    for token in (0x910E, 0x910F):
        a = I()
        fn('glGetIntegerv', None, U, P)(token, C.byref(a))
        caps.append(a.value)
    lanes = min(*caps, 8)
    assert lanes in (4, 8)
    fn('glViewport', None, I, I, I, I)(0, 0, W, H)
    vao, vbo = geometry()
    exercise(vao, lanes)
    display(vao)


if __name__ == '__main__':
    run(compare)
