# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare preview, avatar, glow, RLVa and deferred utilities in GL 4.6 core."""
import ctypes as C
from random import Random

from renderer_post_gl import (D24, F, FRAGMENT, H, I, N, P, RGBA32F, U, VERTEX, W,
                              check, draw, fn, framebuffer, geometry, image, interface,
                              program, run, source)
from renderer_caster_gl import LOOKUP
from shaders import extras
from shaders.user_interface import specialize


# Fragment-only units consume a controlled, post-transform surface. This exercises
# mirror clipping, masking, normal packing and output colour independently of skinning.
SURFACE = """#version 420
in vec3 position;
in vec2 texcoord0;
in vec2 texcoord1;
in vec4 diffuse_color;
in vec3 normal;
out vec3 vary_position;
out vec2 vary_texcoord0;
out vec2 vary_texcoord1;
out vec3 vary_normal;
out vec4 vertex_color;
out vec3 vary_AtmosAttenuation;
out vec3 vary_AdditiveColor;
flat out int vary_texture_index;
void main()
{
    gl_Position = vec4(position, 1);
    vary_position = position;
    vary_texcoord0 = texcoord0;
    vary_texcoord1 = texcoord1;
    vertex_color = diffuse_color;
    vary_normal = normal;
    vary_AtmosAttenuation = vec3(.63,.78,.85);
    vary_AdditiveColor = vec3(.07,.1,.02);
    vary_texture_index = gl_VertexID < 3 ? 1 : 3;
}
"""
IDENTITY = tuple(float(i % 5 == 0) for i in range(16))
ORIGINAL = '#version 420\n#define GBUFFER_FLAG_HAS_ATMOS 0.34\n'


def unit(name, generated, flags):
    if name in extras.NAMES:
        path = extras.OUTPUT if generated else extras.CLASS1
    else:
        path = extras.CLASS1
    text = (path / (name + '.glsl')).read_text(encoding='utf-8')
    if generated:
        return specialize(text, flags)
    return ORIGINAL + ''.join(f'#define {k} {v}\n' for k, v in flags.items()) + text


def pair(name, flags):
    shaders = []
    vertex = name[:-1] + 'V'
    indexed = 'INDEXED' in flags
    flags = {k: v for k, v in flags.items() if k != 'INDEXED'}
    for generated in (False, True):
        pieces = [(VERTEX, unit(vertex, generated, flags) if vertex in extras.NAMES else SURFACE),
                  (FRAGMENT, unit(name, generated, flags))]

        def library(stage, old, new):
            path = new if generated else old
            src = unit(path + '/' + stage, generated, {})
            if old == 'lighting' and indexed and not generated:
                src = src.replace(ORIGINAL, ORIGINAL + LOOKUP)
            pieces.append((FRAGMENT, src))

        library('globalF', 'deferred', 'slang/gbuffer_light')
        if name in extras.LIT:
            helper = 'light' if name == 'avatar/eyeballF' else 'lightAlphaMask'
            helper += 'F' if indexed else 'NonIndexedF'
            library(helper, 'lighting', 'slang/coverage')
            for stage in ('atmosphericsVarsF', 'atmosphericsF', 'gammaF'):
                library(stage, 'windlight', 'slang/air')
        if name in ('deferred/rlvF', 'deferred/blurLightF'):
            library('deferredUtil', 'deferred', 'slang/gbuffer_light')
        if name in extras.LINKED:
            pieces.append((FRAGMENT, source('srgbF', generated)))
        shaders.append(program(pieces))
    lhs, rhs = map(interface, shaders)
    assert lhs == rhs, (name, flags, lhs.items() ^ rhs.items())
    return shaders


def scene():
    random = Random(1977)
    values = [random.uniform(-.13, 1.17) for _ in range(4 * N)]
    diffuse = image(RGBA32F, values)
    noise = image(RGBA32F, values[::-1])
    normal = image(RGBA32F, [.5 + .18 * x for x in values])
    plane = image(D24, [.38 if i % W < W//2 else .21 + i/N * .13 for i in range(N)])
    for handle in (diffuse, noise, normal):
        for slot in (0x2800, 0x2801):
            fn('glTextureParameteri', None, U, U, I)(handle, slot, 0x2601)
    return dict(diffuseMap=diffuse, diffuseRect=diffuse, srcMap=diffuse, lightMap=diffuse, depthMap=plane,
                tex0=normal, tex1=diffuse, tex2=normal, tex3=noise,
                specularMap=noise, normalMap=normal, texture0=diffuse, texture1=noise, glowNoiseMap=noise)


def variants(name):
    if name in extras.LIT:
        yield {'INDEXED': 1}
    if extras.NAMES[name] == 'avatar':
        yield {'HAS_EMISSIVE': 1}
    if name == 'effects/glowExtractF':
        yield {'HAS_NOISE': 1}
    yield {}


def normal_quad():
    # Normgen receives [0,1] positions. Match the fixture's interleaved layout
    # through texcoord0, the only other active attribute in this program.
    rows = []
    for u, v in ((0, 0), (1, 0), (1, 1), (0, 0), (0, 1), (1, 1)):
        rows.extend([u, v] + [0.] * 12 + [u, v])
    data = (F * len(rows))(*rows)
    vao, vbo = U(), U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glCreateBuffers', None, I, P)(1, C.byref(vbo))
    fn('glNamedBufferStorage', None, U, C.c_ssize_t, P, U)(vbo, C.sizeof(data), data, 0)
    fn('glVertexArrayVertexBuffer', None, U, U, U, C.c_ssize_t, I)(vao, 0, vbo, 0, C.sizeof(data)//6)
    return vao


def controls(name, shader, case):
    fn('glUseProgram', None, U)(shader)
    slot = fn('glGetUniformLocation', I, U, C.c_char_p)
    if name == 'deferred/blurLightF':
        loc = slot(shader, b'kern[0]')
        assert loc >= 0
        data = (F * 12)(.5, .61, 0, .35, .29, 1, .2, .15, 2, .07, .04, 3)
        fn('glUniform3fv', None, I, I, P)(loc, 4, data)
    if name == 'deferred/rlvF':
        loc = slot(shader, b'rlvEffectParam3')
        assert loc >= 0
        fn('glUniform2i', None, I, I, I)(loc, case//5, 1 - case//5)


def params(case):
    axis = (1., 0.) if case % 2 else (0., 1.)
    return dict(color=(.5, .25, 1.03, .44), inv_proj=IDENTITY, mirror_flag=float(case == 1),
                clipPlane=(1, -.4, .12, .02), minimum_alpha=(-.25, .48, .82)[case % 3],
                stepX=1/W, stepY=1/H, norm_scale=2.8, bump_code=case, screen_res=(W, H),
                rlvEffectMode=case % 5, rlvEffectParam1=(.02, .12, -.28, 1.),
                rlvEffectParam2=(.26, .36, .86, 1.04), rlvEffectParam4=(8.5, 2.5, -1.6, .35),
                rlvEffectParam5=axis, delta=axis, dist_factor=2.1, kern_scale=1.28,
                glowDelta=(axis[0]/W, axis[1]/H), glowStrength=.23, minLuminance=.16, maxExtractAlpha=.74,
                lumWeights=(.21, .71, .08), warmthWeights=(.56, .32, .12),
                warmthAmount=.24 * case, sky_hdr_scale=1.12)


def compare():
    version = fn('glGetString', C.c_char_p, U)
    print(version(0x1F02).decode(), version(0x1F01).decode(), flush=True)
    assert version(0x1F02).startswith(b'4.6')
    fn('glViewport', None, I, I, I, I)(0, 0, W, H)
    vao, vbo = geometry()
    norm_vao = normal_quad()
    textures = scene()
    targets = {count: framebuffer([image(RGBA32F) for _ in range(count)], image(D24)) for count in (1, 3, 4)}
    programs = draws = 0
    for name in extras.NAMES:
        if not name.endswith('F'):
            continue
        surface = norm_vao if name == 'deferred/normgenF' else vao
        for flags in variants(name):
            shaders = pair(name, flags)
            count = 3 + int('HAS_EMISSIVE' in flags) if extras.NAMES[name] == 'avatar' else 1
            cases = {'deferred/rlvF': 10, 'deferred/genbrdflutF': 1}.get(name, 3)
            for case in range(cases):
                results = []
                for p in shaders:
                    controls(name, p, case)
                    results.append(draw(p, surface, targets[count], textures, params(case)))
                check(*results, (name, flags, case))
                assert max(memoryview(results[0][0]).cast('f')) > 0, (name, 'blank')
                draws += 1
            for p in shaders:
                fn('glDeleteProgram', None, U)(p)
            programs += 1
    print(f'PASS {programs} program pairs, {draws} draws and {N * draws} pixels including D24')


if __name__ == '__main__':
    run(compare)
