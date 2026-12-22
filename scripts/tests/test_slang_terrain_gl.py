# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare terrain, tree and glTF fragments on OpenGL 4.6 core.

python -B scripts/tests/test_slang_terrain_gl.py (Windows NumPy or Linux SDL2)
"""
import ctypes as C
from itertools import product
import math
from pathlib import Path
from random import Random


ROOT = Path(__file__).resolve().parents[2] / 'indra/newview/app_settings/shaders/class1'
WIDTH, HEIGHT = 87, 53
SIZE = WIDTH, HEIGHT
VERSION = '#version 460\n'
COMMON = """
#define MAX_UBO_VEC4S 1024
#define GBUFFER_FLAG_HAS_PBR 0.67
#define GBUFFER_FLAG_HAS_ATMOS 0.34
#define TERRAIN_TRIPLANAR_BLEND_FACTOR 4.00
"""
# Two windings, independent XY/side coordinates, opposite tangent signs
# and slopes covering all seven combinations of active triplanar axes.
VERTEX_SOURCE = """
out vec3 vary_position, pos, vary_normal;
out vec4 vertex_color;
#ifdef TREE
out vec2 vary_texcoord0;
#else
out vec4 vary_texcoord0, vary_texcoord1;
#endif
#ifdef PBR
out vec2 vary_texcoord;
out vec3 vary_tangents[4];
flat out float vary_signs[4];
#if TERRAIN_PLANAR_TEXTURE_SAMPLE_COUNT == 3
out vec3 vary_vertex_normal;
out vec4 vary_coords[10];
#else
out vec4 vary_coords[2];
#endif
#endif
#ifdef GLTF
uniform float handedness;
out vec2 normal_uv, metallic_roughness_uv, occlusion_uv, base_color_uv, emissive_uv;
out vec3 vary_tangent, vary_fragcoord;
flat out float vary_sign;
#endif
void main()
{
    vec2 p = vec2((gl_VertexID<<1)&2, gl_VertexID&2)*2.-1.;
    vec2 uv = p*.5 + .5;
    gl_Position = vec4(p,0.,1.);
    pos = vary_position = vec3(p,-2.8);
    vary_normal = vec3(.24*p.x+.13, .32*p.y, .86);
    vertex_color = vec4(uv.x,.4+uv.y*.6,.71,.64+uv.x*.3);
#ifdef TREE
    vary_texcoord0 = uv;
#else
    vary_texcoord0 = vec4(uv, 1.-uv.y,uv.x);
    vary_texcoord1 = vec4(1.-uv,uv.yx);
#endif
#ifdef PBR
    vary_texcoord = uv;
    for (int i=0; i<4; i++)
    {
        vary_tangents[i] = vec3(.9,.26-.15*i, .07*p.y);
        vary_signs[i] = i%2==0?1.:-1.;
    }
#if TERRAIN_PLANAR_TEXTURE_SAMPLE_COUNT == 3
    vary_vertex_normal = vec3(p, .42-.4*p.y);
#endif
    for (int i=0; i<vary_coords.length(); i++)
    {
        float s = .08*i;
        vary_coords[i] = vec4(uv*.6+s*.4,uv.yx*.7+(1.-s)*.3);
    }
#endif
#ifdef GLTF
    normal_uv = uv.yx;
    metallic_roughness_uv = 1.-uv.yx;
    occlusion_uv = vec2(uv.x,1.-uv.y);
    base_color_uv = uv;
    emissive_uv = 1.-uv;
    vary_tangent = vec3(1.,.14,.11*p.x);
    vary_sign = handedness;
    vary_fragcoord = vec3(p.xy,1.3);
#endif
}
"""
# A deterministic atmosphere, probe and sun. Normals, colour space, all
# seven local lights and BRDFs use the actual separately linked objects.
LIGHT = VERSION + """
void calcAtmosphericVarsLinear(vec3 p, vec3 n, vec3 l,
                               out vec3 sun, out vec3 ambient, out vec3 atten, out vec3 add)
{
    sun = vec3(.72,.49,.56);
    ambient = vec3(.13,.21,.36) * (1.0 + .05*n.z);
    atten = vec3(.84);
    add = vec3(.08);
}
void sampleReflectionProbes(inout vec3 diffuse, inout vec3 spec, vec2 uv, vec3 p,
                            vec3 n, float gloss, bool alpha, vec3 ambient)
{
    diffuse = ambient * (.5 + uv.y*.2);
    spec = vec3(uv,gloss) * .18;
}
float sampleDirectionalShadow(vec3 p, vec3 n, vec2 uv) { return .8 - .6*uv.x; }
vec4 applySkyAndWaterFog(vec3 p, vec3 add, vec3 atten, vec4 c)
{
    return vec4(c.rgb*atten+add,c.a);
}
int alpha_stochastic_mask(float a) { return a > .25 ? -1 : 0; }
"""


def matrix():
    for emissive in (0, 1):
        extra = ('HAS_EMISSIVE',) if emissive else ()
        yield 'treeF', ('TREE', *extra), 3 + emissive
        yield 'terrainF', extra, 3 + emissive
        for detail, planes, paint in product(range(0, -5, -1), (3, 1), (1, 0)):
            yield 'pbrterrainF', ('PBR', f'TERRAIN_PBR_DETAIL {detail}',
                                  f'TERRAIN_PLANAR_TEXTURE_SAMPLE_COUNT {planes}',
                                  f'TERRAIN_PAINT_TYPE {paint}', *extra), 3 + emissive
    # LLViewerShaderMgr admits 1..8 bits. Include 16 as a rounding stress test.
    for precision in (1, 3, 7, 15, 31, 63, 127, 255, 65535):
        yield 'pbrTerrainBakeF', (f'TERRAIN_PAINT_PRECISION {precision}.0',
                                  'TERRAIN_PLANAR_TEXTURE_SAMPLE_COUNT 1', 'TERRAIN_PBR_DETAIL 0'), 1
    for flags in ((), ('UNLIT',), ('ALPHA_BLEND',), ('ALPHA_BLEND', 'HAS_SUN_SHADOW'),
                  ('ALPHA_BLEND', 'UNLIT'), ('ALPHA_BLEND', 'ALPHA_STOCHASTIC'),
                  ('ALPHA_BLEND', 'ALPHA_STOCHASTIC', 'UNLIT')):
        yield 'pbrmetallicroughnessF', ('GLTF', *flags), 1 if flags else 4


def compare():
    from renderer_ui_gl import (I, P, U, S, F, VERTEX, FRAGMENT, RGBA32F, RGBA, FLOAT,
                                ATTACHMENT, FRAMEBUFFER, fn, program, texture)

    string = fn('glGetString', C.c_char_p, U)
    print('GL', string(0x1f02).decode(), string(0x1f01).decode(), flush=True)
    vao = U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glBindVertexArray', None, U)(vao)
    use = fn('glUseProgram', None, U)
    terrain = ROOT / 'slang/terrain'
    fb, ubo = U(), U()
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(fb))
    fn('glBindFramebuffer', None, U, U)(FRAMEBUFFER, fb)
    fn('glViewport', None, I, I, I, I)(0, 0, *SIZE)
    outputs = [texture(RGBA32F, SIZE) for _ in range(4)]
    for i, tex in enumerate(outputs):
        fn('glNamedFramebufferTexture', None, U, U, U, I)(fb, ATTACHMENT+i, tex, 0)
    assert fn('glCheckNamedFramebufferStatus', U, U, U)(fb, FRAMEBUFFER) == 0x8cd5
    param = fn('glTextureParameteri', None, U, U, I)
    bind = fn('glBindTextureUnit', None, U, U)
    loc = fn('glGetUniformLocation', I, U, C.c_char_p)
    one = fn('glUniform1f', None, I, F)
    integer = fn('glUniform1i', None, I, I)
    two = fn('glUniform2f', None, I, F, F)
    three = fn('glUniform3f', None, I, F, F, F)
    four = fn('glUniform4f', None, I, F, F, F, F)
    read = fn('glGetTextureImage', None, U, I, I, I, I, P)
    clear = fn('glClearBufferfv', None, U, I, P)
    rng = Random(954)
    names = ['diffuseMap', 'normalMap', 'metallicRoughnessMap', 'occlusionMap',
             'emissiveMap', 'brdfLut', 'paint_map', 'alpha_ramp']
    names += [f'detail_{i}{suffix}' for i in range(4)
              for suffix in ('', '_base_color', '_metallic_roughness', '_emissive', '_normal')]
    maps = {}
    for name in names:
        values = (F * (32*32*4))()
        for i in range(32*32):
            x, y, z, w = (rng.uniform(.015, .995) for _ in range(4))
            if name == 'normalMap' or name.endswith('_normal'):
                z = .7 + z * .28
            if name == 'paint_map':
                if (i // 32) % 2 == 0:
                    x, y, z = x*.45, y*.45, z*.45
                elif (i // 32) % 4 == 1:
                    y = z = 0.
            if name in ('alpha_ramp', 'diffuseMap') and i % 8 == 0:
                w = .5
            values[i*4:i*4+4] = x, y, z, w
        maps[name] = tex = texture(RGBA32F, (32, 32))
        fn('glTextureSubImage2D', None, U, I, I, I, I, I, U, U, P)(
            tex, 0, 0, 0, 32, 32, RGBA, FLOAT, values)
        for setting in (0x2800, 0x2801):
            param(tex, setting, 0x2600)  # nearest
        for setting in (0x2802, 0x2803):
            param(tex, setting, 0x812f)  # clamp to edge
    # First, interior and final material records are deliberately distinct.
    data = (F * (1024*4))(*(rng.uniform(.1, .9) for _ in range(1024*4)))
    for i in range(11, 1024, 12):
        data[i*4+3] = -1.32
    fn('glCreateBuffers', None, I, P)(1, C.byref(ubo))
    fn('glNamedBufferStorage', None, U, S, P, U)(ubo, C.sizeof(data), data, 0)
    fn('glBindBufferBase', None, U, U, U)(0x8a11, 0, ubo)
    assert not fn('glGetError', U)()

    def linked(name, flags, candidate):
        header = VERSION + COMMON + ''.join('#define ' + flag + '\n' for flag in flags)

        def stage(stage_name):
            if stage_name == 'pbrTerrainBakeF':
                folder = ROOT / ('slang/interface' if candidate else 'interface')
            elif stage_name == 'srgbF':
                folder = ROOT / ('slang/post' if candidate else 'environment')
            elif stage_name in ('globalF', 'deferredUtil'):
                folder = ROOT / ('slang/gbuffer_light' if candidate else 'deferred')
            elif candidate:
                folder = terrain
            else:
                folder = ROOT / ('gltf' if stage_name == 'pbrmetallicroughnessF' else 'deferred')
            source = (folder / (stage_name+'.glsl')).read_text(encoding='utf-8')
            if candidate:
                assert source.count(VERSION) == 1
                source = source.replace(VERSION, '')
            return FRAGMENT, header + source

        objects = [(VERTEX, header + VERTEX_SOURCE), stage(name), stage('globalF'), stage('srgbF')]
        if name in ('pbrterrainF', 'pbrTerrainBakeF'):
            objects.append(stage('pbrterrainUtilF'))
        if 'GLTF' in flags:
            objects.extend([stage('deferredUtil'), (FRAGMENT, LIGHT)])
        return program(objects)

    def render(prog, case, count):
        use(prog)

        def slot(name):
            return loc(prog, name.encode())

        unit = 0
        for name, tex in maps.items():
            address = slot(name)
            if address >= 0:
                bind(unit, tex)
                integer(address, unit)
                unit += 1
        one(slot('minimum_alpha'), .5)
        one(slot('handedness'), -1. if case % 2 else 1.)
        one(slot('mirror_flag'), int(case == 1))
        four(slot('clipPlane'), .7, .35, 0., .13)
        four(slot('minimum_alphas'), .16, .43, .52, .31)
        four(slot('roughnessFactors'), .84, .53, .68, .47)
        four(slot('metallicFactors'), .73, .94, .36, .51)
        for i in range(4):
            four(slot(f'baseColorFactors[{i}]'), .15+i*.18, .83-i*.17, .71+i*.08, .68+i*.1)
            three(slot(f'emissiveColors[{i}]'), .15+i*.19, .23+i*.11, .38-i*.09)
        integer(slot('gltf_material_id'), (3, 999, -1, 0)[case])
        integer(slot('classic_mode'), case % 2)
        three(slot('primary_light_dir'), .6, 0., .8)
        for i in range(1, 8):
            four(slot(f'light_position[{i}]'), .07*i, .35-.11*i, -1.4, 1.)
            three(slot(f'light_direction[{i}]'), 0., 0., -1.)
            four(slot(f'light_attenuation[{i}]'), 0., 0., i % 2, .14)
            three(slot(f'light_diffuse[{i}]'), .13+i*.04, .08, .25)
            two(slot(f'light_deferred_attenuation[{i}]'), 4.+.55*i, .63)
        fn('glDrawBuffers', None, I, P)(count, (U*count)(*(ATTACHMENT+i for i in range(count))))
        for i in range(count):
            clear(0x1800, i, (F*4)(-9., -9., -9., -9.))
        fn('glFrontFace', None, U)(0x900 if case == 1 else 0x901)
        fn('glDrawArrays', None, U, I, I)(4, 0, 3)
        result = [(F * (HEIGHT*WIDTH*4))() for _ in range(count)]
        for i, dst in enumerate(result):
            read(outputs[i], 0, RGBA, FLOAT, C.sizeof(dst), dst)
        assert not fn('glGetError', U)()
        assert all(all(map(math.isfinite, dst)) for dst in result) and any(x != -9. for x in result[0])
        return result

    total = 0
    failures = []
    for name, flags, count in matrix():
        programs = [linked(name, flags, c) for c in (False, True)]
        for case in range(4 if 'GLTF' in flags else 2):
            ref, actual = [render(p, case, count) for p in programs]
            total += WIDTH*HEIGHT
            for i, (a, b) in enumerate(zip(ref, actual)):
                if bytes(a) != bytes(b):
                    failures.append((name, flags, case, i, max(abs(x-y) for x, y in zip(a, b))))
        for prog in programs:
            fn('glDeleteProgram', None, U)(prog)
    print('Compared', total, 'terrain, foliage, paint bake and native glTF pixels')
    assert not failures, failures


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('These controls require Python assertions')
    from renderer_ui_gl import run
    run(compare)
