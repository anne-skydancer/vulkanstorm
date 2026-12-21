# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the class-2 alpha surface against the viewer with real linked GL objects."""
import ctypes as C
from random import Random

from renderer_caster_gl import LOOKUP
from renderer_post_gl import (D24, F, FRAGMENT, H, I, N, P, R32UI, RGBA32F, U, VERTEX, W,
                              check, draw, fn, framebuffer, geometry, image, interface, program, run, source)
from shaders import legacy_alpha as alpha
from shaders.user_interface import specialize


LANES = 4
ORIGINAL = '#version 420\n#define MAX_JOINTS_PER_MESH_OBJECT 110\n'
SHADED = ('world', 'skinned', 'hud', 'avatar', 'impostor', 'skinned-impostor')
READ = """#version 460
uniform sampler2DMS rgba;
uniform sampler2DMS depth;
uniform int lane;
layout(location = 0) out vec4 result;
void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    result = texelFetch(rgba, pixel, lane);
    gl_FragDepth = texelFetch(depth, pixel, lane).r;
}
"""
READ_MOTION = """#version 460
layout(binding=0) uniform usampler2D x;
layout(binding=1) uniform usampler2D y;
layout(binding=2) uniform usampler2D identity;
layout(location=0) out uvec4 result;
void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    result = uvec4(texelFetch(x, pixel, 0).r, texelFetch(y, pixel, 0).r,
                   texelFetch(identity, pixel, 0).r, 1u);
}
"""
EYE = (1., 0., 0., 0., 0., 1., 0., 0., 0., 0., 1., 0., 0., 0., -2., 1.)
PROJ = (1., 0., 0., 0., 0., 1., 0., 0., 0., 0., .1, 0., 0., 0., .2, 1.)
SHADOW = (.5, 0., 0., 0., 0., .5, 0., 0., 0., 0., .1, 0., .5, .5, .7, 1.)
IDENTITY = tuple(float(i % 5 == 0) for i in range(16))


def library(old, new, generated, flags=None, stage=FRAGMENT):
    flags = flags or {}
    path = alpha.CLASS1 / (new if generated else old)
    text = path.with_suffix('.glsl').read_text(encoding='utf-8')
    if generated:
        return stage, specialize(text, flags)
    return stage, ORIGINAL + ''.join(f'#define {k} {v}\n' for k, v in flags.items()) + text


def stages(name, sun, mode, generated):
    avatar = name == 'avatar'
    flags = {'USE_DIFFUSE_TEX': 1, 'IS_AVATAR_SKIN': 1} if avatar else {
        'USE_INDEXED_TEX': 1, 'USE_VERTEX_COLOR': 1, 'HAS_ALPHA_MASK': 1}
    if name.startswith('skinned'):
        flags['HAS_SKIN'] = 1
    if name == 'hud':
        flags['IS_HUD'] = 1
    if 'impostor' in name:
        flags['FOR_IMPOSTOR'] = 1
    if sun:
        flags['HAS_SUN_SHADOW'] = 1
    if mode:
        flags['ALPHA_STOCHASTIC'] = 1
    if mode == 'motion':
        flags.update(main='alpha_motion_surface', alpha_stochastic_mask='alpha_motion_mask')
    if generated:
        fragment = specialize((alpha.OUTPUT / 'alphaF.glsl').read_text(encoding='utf-8'), flags)
    else:
        body = (alpha.CLASS1.parent / 'class2/deferred/alphaF.glsl').read_text(encoding='utf-8')
        fragment = ORIGINAL + ''.join(f'#define {k} {v}\n' for k, v in flags.items())
        fragment += ('' if avatar else LOOKUP) + body

    yield FRAGMENT, fragment
    yield library('deferred/alphaV', 'slang/geometry/deferred/alphaV', generated, flags, VERTEX)
    if not avatar:
        yield library('objects/indexedTextureV', 'slang/world/indexedTextureV', generated, stage=VERTEX)
    if avatar or 'HAS_SKIN' in flags:
        skin = 'avatarSkinV' if avatar else 'objectSkinV'
        yield library('avatar/' + skin, 'slang/world/' + skin, generated, stage=VERTEX)
    if mode == 'motion':
        yield library('deferred/alphaStochasticMotionV', 'slang/geometry/deferred/alphaStochasticMotionV',
                      generated, flags, VERTEX)
        yield FRAGMENT, (alpha.CLASS1 / 'slang/motion/alphaMotionF.glsl').read_text(encoding='utf-8')
    if mode:
        for helper in ('alphaStochasticF', 'stochasticSampleF'):
            yield FRAGMENT, source(helper, generated)
    yield library('deferred/globalF', 'slang/gbuffer_light/globalF', generated)
    yield library('deferred/deferredUtil', 'slang/gbuffer_light/deferredUtil', generated,
                  {'SHADOW_NL_MULTIPLY': 1} if sun else {})
    yield FRAGMENT, source('srgbF', generated)
    if 'impostor' not in name:
        yield library('windlight/atmosphericsVarsV', 'slang/world/atmosphericsVarsV', generated, stage=VERTEX)
        yield library('windlight/atmosphericsFuncs', 'slang/world/atmosphericsFuncs', generated,
                      {'FRAGMENT_SHADER': 1})
        yield library('../class2/deferred/reflectionProbeF', 'slang/gbuffer_light/reflectionProbe2', generated)
        for helper in ('atmosphericsVarsF', 'atmosphericsF', 'gammaF'):
            yield library('windlight/' + helper, 'slang/air/' + helper, generated)
        yield library('environment/waterFogF', 'slang/air/waterFogF', generated)
    if sun and not mode:
        yield library('deferred/shadowUtil', 'slang/sun/shadowUtil', generated, {'SUN_SHADOW': 1})


def pair(name, sun, mode):
    programs = [program(list(stages(name, sun, mode, side))) for side in (False, True)]
    a, b = map(interface, programs)
    assert a == b, (name, sun, mode, a.items() ^ b.items())
    if mode:
        assert ('Uniform', 'stoch_masks') in b
    if mode == 'motion':
        assert all(('Uniform', key) in b for key in ('motionX', 'motionY', 'motionIdentity', 'motionKey'))
    return programs


def textures():
    rng = Random(774)
    maps = {}
    for i in range(4):
        pixels = [v for j in range(N) for v in (rng.random(), rng.random(), rng.random(), (j + i) % 17 / 16)]
        maps[f'tex{i}'] = image(RGBA32F, pixels)
    maps['diffuseMap'] = maps['tex0']
    maps['cloud_shadow_map'] = maps['tex2']
    table = [rng.getrandbits(8 if i < 2048 * 9 else 12) for i in range(2048 * 11)]
    maps['stoch_masks'] = image(R32UI, table, size=(2048, 11))
    for i in range(4):
        depth = image(D24, [.46 + .08 * ((i + j // 9) % 2) for j in range(N)])
        fn('glTextureParameteri', None, U, U, I)(depth, 0x884C, 0x884E)
        maps[f'shadowMap{i}'] = depth
    return maps


def controls(shader, vao, name, slot, mode):
    fn('glUseProgram', None, U)(shader)
    fn('glBindVertexArray', None, U)(vao)
    loc = fn('glGetUniformLocation', I, U, C.c_char_p)
    palette = loc(shader, b'matrixPalette[0]')
    if name == 'avatar':
        pose = [v for i in (0, 1, 2) for row in range(15) for v in EYE[i::4]]
        fn('glUniform4fv', None, I, I, P)(palette, 45, (F * 180)(*pose))
    elif name.startswith('skinned'):
        pose = [v for j in range(2) for i in range(3) for v in IDENTITY[i::4]]
        for field in (b'matrixPalette[0]', b'motionPalette[0]'):
            fn('glUniformMatrix3x4fv', None, I, I, C.c_ubyte, P)(loc(shader, field), 2, 0, (F * 24)(*pose))
    for field in (b'normal_matrix', b'env_mat'):
        fn('glUniformMatrix3fv', None, I, I, C.c_ubyte, P)(loc(shader, field), 1, 0, (F * 9)(1,0,0,0,1,0,0,0,1))
    fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)(
        loc(shader, b'shadow_matrix[0]'), 4, 0, (F * 64)(*(SHADOW * 4)))
    props = {'light_position': [(.22 * i - .75, .1 * i - .4, -.28, 1.) for i in range(8)],
             'light_attenuation': [(.6 + .065 * i, .95, i % 2, .5) for i in range(8)],
             'light_diffuse': [(.025 * i, .08, .03 * (7 - i)) for i in range(8)],
             'light_direction': [(.28, -.16, -.9)] * 8}
    for key, array in props.items():
        size = len(array[0])
        fn(f'glUniform{size}fv', None, I, I, P)(
            loc(shader, (key + '[0]').encode()), 8, (F * (8 * size))(*(v for row in array for v in row)))
    if mode == 'motion':
        fn('glUniform1ui', None, I, U)(loc(shader, b'motionKey'), 0x34500008)
    attr = fn('glGetAttribLocation', I, U, C.c_char_p)
    for symbol in (b'texture_index', b'weight'):
        index = attr(shader, symbol)
        if index >= 0:
            fn('glDisableVertexArrayAttrib', None, U, U)(vao, index)
            if symbol == b'texture_index':
                fn('glVertexAttribI1i', None, U, I)(index, slot)
            else:
                fn('glVertexAttrib4f', None, U, F, F, F, F)(index, .25, 0, 0, 0)


def params(case):
    return dict(modelview_matrix=EYE, texture_matrix0=IDENTITY, projection_matrix=PROJ, near_clip=.2,
                shadow_clip=(3, 5, 8, 15), shadow_res=(W, H), shadow_bias=.001, shadow_offset=.01,
                mirror_flag=float(case == 2), clipPlane=(.75, -.25, .02, .26), minimum_alpha=.25,
                waterSign=float(case % 2), waterPlane=(.12, .02, 1, 2), waterFogColor=(.16, .22, .58, .6),
                waterFogDensity=.21, waterFogKS=.02, classic_mode=case % 2, sky_hdr_scale=1.1,
                primary_light_dir=(.2, .35, .91), primary_light_color=(.91, .86, .71),
                primary_shadow_strength=.95, sky_ambient_scale=.82, sky_sunlight_scale=.89, cloud_shadow=.3,
                ambient_color=(.3, .2, .17), blue_horizon=(.29, .41, .67), blue_density=(.24, .26, .31),
                haze_horizon=.17, haze_density=.27, density_multiplier=.1, distance_multiplier=.9,
                max_y=700., glow=(.31, .12, .63), sun_glow_norm=(.1, .2, .81), sun_dir=(.1, .3, .82),
                sun_moon_glow_factor=.76, reflection_probe_ambiance=.46, screen_res=(W, H),
                cloud_shadow_mat=SHADOW, cloud_shadow_params=(.34, 0., .15, 0.),
                st_mode=(1, 2, 3, 2, 2)[case], st_frame=case*3, st_seed=-40001, st_min_alpha=.54,
                st_samples_hw=LANES, st_samples=8, motionModelView=EYE, motionProjection=PROJ,
                motionValid=2, motionSize=(W, H))


def collector(images):
    for index, handle in enumerate(images):
        fn('glClearTexImage', None, U, I, U, U, P)(handle, 0, 0x8D94, 0x1405, C.byref(U(0xffffffff)))
        fn('glBindImageTexture', None, U, U, I, C.c_ubyte, I, U, U)(index+1, handle, 0, 0, 0, 0x88BA, R32UI)


def read_motion(target, images, shader, vao):
    # Read all three stores through a single RGBA32UI pass. WSLg D3D12 can
    # stall reading just-written R32UI image units back to the CPU directly.
    from renderer_ui_gl import bind_geometry
    fn('glMemoryBarrier', None, U)(0x20 | 0x100 | 0x8)
    fn('glBindFramebuffer', None, U, U)(0x8D40, target[0])
    bind_geometry(shader, vao)
    fn('glUseProgram', None, U)(shader)
    fn('glDisable', None, U)(0x0B71)
    for i, handle in enumerate(images):
        fn('glBindImageTexture', None, U, U, I, C.c_ubyte, I, U, U)(i+1, 0, 0, 0, 0, 0x88BA, R32UI)
        fn('glBindTextureUnit', None, U, U)(i, handle)
    fn('glDrawArrays', None, U, I, I)(4, 0, 6)
    values = (U * (N * 4))()
    fn('glFlush', None)()
    fn('glReadPixels', None, I, I, I, I, U, U, P)(0, 0, W, H, 0x8D99, 0x1405, values)
    assert not fn('glGetError', U)()
    return bytes(values)


def compare():
    version = fn('glGetString', C.c_char_p, U)
    print(version(0x1F02).decode(), version(0x1F01).decode(), flush=True)
    assert version(0x1F02).startswith(b'4.6')
    fn('glViewport', None, I, I, I, I)(0, 0, W, H)
    maps = textures()
    target = framebuffer([image(RGBA32F)], image(D24))
    color, depth = image(RGBA32F, lanes=LANES), image(D24, lanes=LANES)
    msaa = framebuffer([color], depth)
    read = program([(VERTEX, source('postDeferredNoTCV', True)), (FRAGMENT, READ)])
    read_vao, _ = geometry()
    motion = [image(R32UI) for i in range(3)]
    motion_target = framebuffer([image(0x8D70)])
    motion_read = program([(VERTEX, source('postDeferredNoTCV', True)), (FRAGMENT, READ_MOTION)])
    draws = links = 0
    witnesses = set()
    for name in SHADED:
        for sun in (False, True):
            modes = (None, 'coverage', 'motion') if name in ('world', 'skinned') else (None,)
            for mode in modes:
                linked = pair(name, sun, mode)
                links += 1
                vao, _ = geometry()
                for case in range(5):
                    results = []
                    tracked = []
                    for shader in linked:
                        controls(shader, vao, name, case, mode)
                        if mode == 'motion':
                            collector(motion)
                        dest = msaa if mode else target
                        fn('glClearNamedFramebufferfv', None, U, U, I, P)(dest[0], 0x1801, 0, C.byref(F(1)))
                        if mode:
                            draw(shader, vao, dest, maps, params(case), capture=False)
                            if mode == 'motion':
                                tracked.append(read_motion(motion_target, motion, motion_read, read_vao))
                            pixels = [part for lane in range(LANES) for part in
                                      draw(read, read_vao, target, dict(rgba=color, depth=depth), dict(lane=lane))]
                        else:
                            pixels = draw(shader, vao, dest, maps, params(case))
                        results.append(pixels)
                    check(*results, (name, sun, mode, case))
                    if tracked:
                        assert tracked[0] == tracked[1], (name, sun, 'motion images', case)
                        assert 0x34500008 in memoryview(tracked[0]).cast('I')[2::4], ('empty motion', case)
                    if mode and case == 1:
                        witnesses.update(results[0][::2])
                    if not mode:
                        assert max(memoryview(results[0][0]).cast('f')) > 0, (name, 'blank', case)
                    draws += 1
                for shader in linked:
                    fn('glDeleteProgram', None, U)(shader)
    assert len(witnesses) >= LANES, 'sample coverage did not vary'
    print(f'PASS {links} program pairs, {draws} draws and {N * draws} pixels including D24, MSAA and motion')


if __name__ == '__main__':
    run(compare)
