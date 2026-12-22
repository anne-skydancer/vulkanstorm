# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the viewer PBR blend, stochastic and motion programs on OpenGL 4.6."""
import ctypes as C
from random import Random

from renderer_legacy_alpha_gl import (LANES, READ, READ_MOTION, IDENTITY, collector, controls, library,
                                      params, read_motion, textures)
from renderer_post_gl import (D24, F, FRAGMENT, H, I, N, P, R32UI, RGBA32F, U, VERTEX, W,
                              check, draw, fn, framebuffer, geometry, image, interface, program, run, source)
from renderer_ui_gl import cube, probe_data
from shaders import pbr_alpha as alpha


def stages(name, sun, mode, masked, probes, generated):
    flags = {}
    if name == 'skinned':
        flags['HAS_SKIN'] = 1
    if name == 'hud':
        flags['IS_HUD'] = 1
    if masked:
        flags['HAS_ALPHA_MASK'] = 1
    if sun:
        flags['HAS_SUN_SHADOW'] = 1
    if mode:
        flags['ALPHA_STOCHASTIC'] = 1
    if mode == 'motion':
        flags.update(main='alpha_motion_surface', alpha_stochastic_mask='alpha_motion_mask')
    if generated:
        fragment = (alpha.OUTPUT / 'pbralphaF.glsl').read_text(encoding='utf-8')
        keys = tuple(k for k in flags if k.isupper())
        yield FRAGMENT, alpha.surface(fragment, keys, mode == 'motion')
    else:
        yield library('../class2/deferred/pbralphaF', '', False, flags)
    yield library('deferred/pbralphaV', 'slang/geometry/deferred/pbralphaV', generated, flags, VERTEX)
    yield library('deferred/textureUtilV', 'slang/world/textureUtilV', generated, stage=VERTEX)
    if name == 'skinned':
        yield library('avatar/objectSkinV', 'slang/world/objectSkinV', generated, stage=VERTEX)
    if mode == 'motion':
        yield library('deferred/alphaStochasticMotionV', 'slang/geometry/deferred/alphaStochasticMotionV',
                      generated, flags, VERTEX)
        yield FRAGMENT, (alpha.CLASS1 / 'slang/motion/alphaMotionF.glsl').read_text(encoding='utf-8')
    yield FRAGMENT, source('srgbF', generated)
    if name == 'hud':
        return
    yield library('deferred/globalF', 'slang/gbuffer_light/globalF', generated)
    yield library('deferred/deferredUtil', 'slang/gbuffer_light/deferredUtil', generated,
                  {'SHADOW_NL_MULTIPLY': 1} if sun else {})
    if mode:
        yield FRAGMENT, source('stochasticSampleF', generated)
        yield FRAGMENT, source('alphaStochasticF', generated)
    yield library('windlight/atmosphericsVarsV', 'slang/world/atmosphericsVarsV', generated, stage=VERTEX)
    yield library('windlight/atmosphericsFuncs', 'slang/world/atmosphericsFuncs', generated,
                  {'FRAGMENT_SHADER': 1})
    for helper in ('atmosphericsVarsF', 'atmosphericsF', 'gammaF'):
        yield library('windlight/' + helper, 'slang/air/' + helper, generated)
    yield library('environment/waterFogF', 'slang/air/waterFogF', generated)
    if probes:
        yield library('../class3/deferred/reflectionProbeF', 'slang/gbuffer_light/reflectionProbe3',
                      generated, {'REFMAP_LEVEL': 2, 'REF_SAMPLE_COUNT': 32})
    else:
        yield library('../class2/deferred/reflectionProbeF', 'slang/gbuffer_light/reflectionProbe2', generated)
    if sun:
        yield library('deferred/shadowUtil', 'slang/sun/shadowUtil', generated, {'SUN_SHADOW': 1})


def images():
    maps = textures()
    rng = Random(3915)
    environment = U()
    fn('glCreateTextures', None, U, I, P)(0x8513, 1, C.byref(environment))
    fn('glTextureStorage2D', None, U, I, U, I, I)(environment, 1, RGBA32F, 16, 16)
    data = (F * (16 * 16 * 6 * 4))(*(rng.random() for _ in range(16 * 16 * 6 * 4)))
    fn('glTextureSubImage3D', None, U, I, I, I, I, I, I, I, U, U, P)(
        environment, 0, 0, 0, 0, 16, 16, 6, 0x1908, 0x1406, data)
    probe_data()
    maps.update(bumpMap=maps.pop('tex1'), emissiveMap=maps.pop('tex2'), specularMap=maps.pop('tex3'),
                brdfLut=maps.pop('tex0'), environmentMap=environment.value,
                irradianceProbes=cube(), reflectionProbes=cube())
    return maps


def settings(shader, vao, name, case, mode):
    controls(shader, vao, name, case, mode)

    def upload(symbol, data):
        loc = fn('glGetUniformLocation', I, U, C.c_char_p)(shader, (symbol + '[0]').encode())
        size = len(data[0])
        values = (F * (size * len(data)))(*(v for row in data for v in row))
        fn(f'glUniform{size}fv', None, I, I, P)(loc, len(data), values)

    upload('light_deferred_attenuation', [(3.1 + .21 * i, .6 + .02 * i) for i in range(8)])
    for i, key in enumerate(('base_color', 'normal', 'metallic_roughness', 'emissive')):
        upload('texture_' + key + '_transform', [(1. - i*.14, .8 + i*.12, .29 * i, 0.), (.12, -.21, 0., 0.)])
    values = params(case)
    values.update(modelview_projection_matrix=IDENTITY, roughnessFactor=.65, metallicFactor=.48,
                  emissiveColor=(.38, .56, .23), max_probe_lod=5.)
    return values


def variants():
    for mask in (False, True):
        yield 'hud', False, None, mask, False
        for name in ('world', 'skinned'):
            for sun in (False, True):
                yield name, sun, None, mask, False
                if not mask:
                    yield name, sun, None, mask, True
                    yield name, sun, 'coverage', mask, False
                    yield name, sun, 'motion', mask, False
            if mask:
                yield name, False, 'coverage', mask, False
                yield name, True, 'motion', mask, False


def compare():
    version = fn('glGetString', C.c_char_p, U)
    print(version(0x1F02).decode(), version(0x1F01).decode(), flush=True)
    assert version(0x1F02).startswith(b'4.6')
    fn('glViewport', None, I, I, I, I)(0, 0, W, H)
    maps = images()
    target = framebuffer([image(RGBA32F)], image(D24))
    color, depth = image(RGBA32F, lanes=LANES), image(D24, lanes=LANES)
    msaa = framebuffer([color], depth)
    fullscreen = (VERTEX, source('postDeferredNoTCV', True))
    read = program([fullscreen, (FRAGMENT, READ)])
    read_vao, _ = geometry()
    motion = [image(R32UI) for _ in range(3)]
    motion_target = framebuffer([image(0x8D70)])
    motion_read = program([fullscreen, (FRAGMENT, READ_MOTION)])
    draws = links = samples = 0
    for variant in variants():
        name, _, mode, _, _ = variant
        linked = [program(list(stages(*variant, side))) for side in (False, True)]
        before, after = map(interface, linked)
        assert before == after, (variant, before.items() ^ after.items())
        # Match the viewer's live sampler set. Binding inactive cube and
        # array targets on unrelated units stalls D24 readback on WSLg.
        active = {key: value for key, value in maps.items() if ('Uniform', key) in after}
        if mode:
            assert ('Uniform', 'stoch_masks') in after
            assert ('Uniform', 'bumpMap') not in after
        if mode == 'motion':
            assert all(('Uniform', key) in after for key in ('motionX', 'motionY', 'motionIdentity', 'motionKey'))
        links += 1
        vao, _ = geometry()
        for case in range(5 if mode else 3):
            results = []
            tracked = []
            for shader in linked:
                values = settings(shader, vao, name, case, mode)
                if mode == 'motion':
                    collector(motion)
                dest = msaa if mode else target
                fn('glClearNamedFramebufferfv', None, U, U, I, P)(dest[0], 0x1801, 0, C.byref(F(1)))
                if mode:
                    draw(shader, vao, dest, active, values, capture=False)
                    if mode == 'motion':
                        tracked.append(read_motion(motion_target, motion, motion_read, read_vao))
                    pixels = [part for lane in range(LANES) for part in
                              draw(read, read_vao, target, dict(rgba=color, depth=depth), dict(lane=lane))]
                else:
                    pixels = draw(shader, vao, dest, active, values)
                results.append(pixels)
            check(*results, (variant, case))
            if tracked:
                assert tracked[0] == tracked[1], (variant, 'motion images', case)
                assert 0x34500008 in memoryview(tracked[0]).cast('I')[2::4], ('empty motion', case)
            if mode and case == 1:
                assert len(set(results[0][::2])) == LANES, ('empty coverage', variant)
            if not mode:
                assert max(memoryview(results[0][0]).cast('f')) > 0, (variant, 'blank', case)
            draws += 1
            samples += LANES if mode else 1
        for shader in linked:
            fn('glDeleteProgram', None, U)(shader)
        print('PASS', variant, flush=True)
    print(f'PASS {links} PBR alpha program pairs, {draws} paired draws, {samples*N:,} RGBA32F/D24 samples')


if __name__ == '__main__':
    run(compare)
