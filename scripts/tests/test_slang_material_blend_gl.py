# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the viewer's blended material, opacity and motion programs on GL 4.6.

python -B scripts/tests/test_slang_material_blend_gl.py (Windows NumPy or Linux SDL2)
"""
import ctypes as C
from itertools import product
import math
from pathlib import Path
from random import Random


ROOT = Path(__file__).resolve().parents[2] / 'indra/newview/app_settings/shaders/class1'
WIDTH, HEIGHT = 37, 23
VERSION = '#version 460\n'
MODE = '#define main alpha_motion_surface\n#define alpha_stochastic_mask alpha_motion_mask\n'
DEFINES = '#define MAX_JOINTS_PER_MESH_OBJECT 110\n#define DIFFUSE_ALPHA_MODE 1\n'
MS, TEX, R32UI, UINT, RED_INT = 0x9100, 0x0de1, 0x8236, 0x1405, 0x8d94
# Only the sky and directional visibility are synthetic. Water, mirrors, the
# mipmapped fallback reflection probe, legacy BRDF, skin, opacity / motion and
# the stochastic sample selector are all separately linked viewer objects.
SKY = VERSION + """
void calcAtmosphericVarsLinear(vec3 p, vec3 n, vec3 l,
                               out vec3 sun, out vec3 ambient, out vec3 atten, out vec3 add)
{
    sun = vec3(.79,.52,.45);
    ambient = vec3(.11,.23,.31) * (1.0 + .05*n.z);
    atten = vec3(.76);
    add = vec3(.12);
}
float sampleDirectionalShadow(vec3 p, vec3 n, vec2 uv) { return .8 - .65*uv.x; }
vec4 applySkyAndWaterFog(vec3 p, vec3 add, vec3 atten, vec4 c)
{
    return vec4(c.rgb*atten+add,c.a);
}
"""
# Read every sample separately. An average could hide a permuted mask.
READ_V = VERSION + """
void main()
{
    vec2 p = vec2((gl_VertexID<<1)&2, gl_VertexID&2)*2.-1.;
    gl_Position=vec4(p,0.,1.);
}
"""
READ_F = VERSION + """
uniform sampler2DMS layers;
out vec4 result;
void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    int width = textureSize(layers).x;
    result = texelFetch(layers, ivec2(pixel.x % width, pixel.y), pixel.x / width);
}
"""


def compare():
    from renderer_ui_gl import (I, P, U, F, VERTEX, FRAGMENT, RGBA32F, RGBA, FLOAT, ATTACHMENT,
                                FRAMEBUFFER, fn, program, texture, geometry, bind_geometry)

    info = fn('glGetString', C.c_char_p, U)
    print('GL', info(0x1f02).decode(), info(0x1f01).decode(), flush=True)
    use = fn('glUseProgram', None, U)
    draw = fn('glDrawArrays', None, U, I, I)
    bind = fn('glBindTextureUnit', None, U, U)
    viewport = fn('glViewport', None, I, I, I, I)
    loc = fn('glGetUniformLocation', I, U, C.c_char_p)
    one = fn('glUniform1f', None, I, F)
    integer = fn('glUniform1i', None, I, I)
    two = fn('glUniform2f', None, I, F, F)
    three = fn('glUniform3f', None, I, F, F, F)
    four = fn('glUniform4f', None, I, F, F, F, F)
    upload = fn('glTextureSubImage2D', None, U, I, I, I, I, I, U, U, P)
    read = fn('glGetTextureImage', None, U, I, I, I, I, P)
    param = fn('glTextureParameteri', None, U, U, I)
    switch = fn('glBindFramebuffer', None, U, U)
    barrier = fn('glMemoryBarrier', None, U)
    vao, vbo = geometry()
    reader = program([(VERTEX, READ_V), (FRAGMENT, READ_F)])
    samples = (I*32)()
    fn('glGetInternalformativ', None, U, U, U, I, P)(MS, RGBA32F, 0x80a9, len(samples), samples)
    lanes = max(n for n in samples if 2 <= n <= 8)
    print(lanes, 'samples per pixel', flush=True)
    size = WIDTH, HEIGHT
    wide = WIDTH * lanes, HEIGHT
    frame = U()
    fn('glCreateTextures', None, U, I, P)(MS, 1, C.byref(frame))
    fn('glTextureStorage2DMultisample', None, U, I, U, I, I, C.c_ubyte)(frame, lanes, RGBA32F, *size, 1)
    copy = texture(RGBA32F, wide)
    fbos = (U*2)()
    fn('glCreateFramebuffers', None, I, P)(2, fbos)
    for fb, tex in zip(fbos, (frame, copy)):
        fn('glNamedFramebufferTexture', None, U, U, U, I)(fb, ATTACHMENT, tex, 0)
        assert fn('glCheckNamedFramebufferStatus', U, U, U)(fb, FRAMEBUFFER) == 0x8cd5
    rng = Random(699)
    maps = {}
    for name in ('diffuseMap', 'bumpMap', 'specularMap', 'lightFunc'):
        values = (F * (32*32*4))()
        for i in range(32*32):
            x, y, z, w = (rng.uniform(.03, .95) for _ in range(4))
            if name == 'bumpMap':
                x, y, z = (x-.5)*.8+.5, (y-.5)*.8+.5, .76+.21*z
            if name in ('bumpMap', 'specularMap'):
                # Zero multiplier on one side of a derivative quad.
                w = 0. if i % 2 else w
            if name == 'diffuseMap' and i % 5 < 2:
                w = float(i % 5)
            values[i*4:i*4+4] = x, y, z, w
        maps[name] = tex = texture(RGBA32F, (32, 32))
        upload(tex, 0, 0, 0, 32, 32, RGBA, FLOAT, values)
        for setting in (0x2800, 0x2801):
            param(tex, setting, 0x2600)
    cube = U()
    fn('glCreateTextures', None, U, I, P)(0x8513, 1, C.byref(cube))
    fn('glTextureStorage2D', None, U, I, U, I, I)(cube, 6, RGBA32F, 32, 32)
    # Give each mip its own values so implicit LOD changes affect the result.
    for level in range(6):
        w = 32 >> level
        values = (F*(w*w*6*4))(*(rng.uniform(.01, .84) for _ in range(w*w*6*4)))
        fn('glTextureSubImage3D', None, U, I, I, I, I, I, I, I, U, U, P)(
            cube, level, 0, 0, 0, w, w, 6, RGBA, FLOAT, values)
    maps['environmentMap'] = cube.value
    masks = texture(R32UI, (2048, 11))
    masks_data = (U*(2048*11))()
    for r in range(9):
        for i in range(2048):
            masks_data[r*2048+i] = sum(1 << x for x in rng.sample(range(8), r))
    for i, rank in enumerate(rng.sample(range(4096), 4096)):
        masks_data[2048*9+i] = rank
    upload(masks, 0, 0, 0, 2048, 11, RED_INT, UINT, masks_data)
    for setting in (0x2800, 0x2801):
        param(masks, setting, 0x2600)
    maps['stoch_masks'] = masks
    images = [texture(R32UI, size) for _ in range(3)]
    for index, handle in enumerate(images, 1):
        fn('glBindImageTexture', None, U, U, I, C.c_ubyte, I, U, U)(index, handle, 0, 0, 0, 0x88ba, R32UI)
    assert not fn('glGetError', U)()

    def linked(candidate, flags, motion):
        header = VERSION + DEFINES + ''.join('#define ' + flag + ' 1\n' for flag in flags)
        redirect = MODE if motion else ''

        def stage(kind, original, generated, surface=False):
            path = ROOT / ('slang/' + generated if candidate else original)
            source = path.with_suffix('.glsl').read_text(encoding='utf-8')
            if candidate:
                assert source.count(VERSION) == 1
                source = source.replace(VERSION, '')
            return kind, header + (redirect if surface else '') + source

        objects = [stage(VERTEX, 'deferred/materialV', 'geometry/deferred/materialV', True),
                   stage(FRAGMENT, '../class3/deferred/materialF', 'material_blend/materialF', True),
                   stage(FRAGMENT, 'deferred/globalF', 'gbuffer_light/globalF'),
                   stage(FRAGMENT, 'environment/srgbF', 'post/srgbF'),
                   stage(FRAGMENT, 'deferred/deferredUtil', 'gbuffer_light/deferredUtil'),
                   stage(FRAGMENT, '../class2/deferred/reflectionProbeF', 'gbuffer_light/reflectionProbe2'),
                   (FRAGMENT, SKY)]
        if 'HAS_SKIN' in flags:
            objects.append(stage(VERTEX, 'avatar/objectSkinV', 'world/objectSkinV'))
        if 'ALPHA_STOCHASTIC' in flags:
            for name in ('alphaStochasticF', 'stochasticSampleF'):
                objects.append(stage(FRAGMENT, 'deferred/' + name, 'post/' + name))
        if motion:
            objects.append(stage(VERTEX, 'deferred/alphaStochasticMotionV',
                                 'geometry/deferred/alphaStochasticMotionV', True))
            objects.append((FRAGMENT, (ROOT/'slang/motion/alphaMotionF.glsl').read_text(encoding='utf-8')))
        return program(objects)

    def render(prog, case, mode, motion):
        def slot(name):
            return loc(prog, name.encode())

        use(prog)
        bind_geometry(prog, vao)
        for i, (name, tex) in enumerate(maps.items()):
            integer(slot(name), i)
            bind(i, tex)
        env, gloss, emissive, classic = case
        one(slot('env_intensity'), env)
        one(slot('emissive_brightness'), emissive)
        four(slot('specular_color'), .91, .86, .73, gloss)
        integer(slot('classic_mode'), classic)
        one(slot('reflection_probe_ambiance'), .5)
        three(slot('primary_light_dir'), 0., .6, .8)
        one(slot('mirror_flag'), classic)
        four(slot('clipPlane'), .8, -.1, 0., .39)
        one(slot('waterSign'), 1. if classic else -1.)
        four(slot('waterPlane'), .13, .6, 0., 0.)
        for i in range(1, 8):
            four(slot(f'light_position[{i}]'), -.36+.12*i, .4-.09*i, -.54, 1.)
            three(slot(f'light_direction[{i}]'), 0., 0., -1.)
            four(slot(f'light_attenuation[{i}]'), .2+.04*i, .89, i % 2, .14)
            three(slot(f'light_diffuse[{i}]'), .09+i*.07, .16, .29)
        for name, value in (('st_mode', mode), ('st_samples_hw', lanes), ('st_samples', 8),
                            ('st_seed', 123), ('st_frame', 209)):
            integer(slot(name), value)
        one(slot('st_min_alpha'), .42)
        identity = [float(i%5 == 0) for i in range(16)]
        view, projection, previous = identity.copy(), identity.copy(), identity.copy()
        view[14] = -2.35
        previous[14], previous[12] = -2.35, .08
        projection[10] = .21
        for name, value in (('modelview_matrix', view), ('texture_matrix0', identity),
                            ('projection_matrix', projection), ('motionModelView', previous),
                            ('motionProjection', projection)):
            fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)(slot(name), 1, 0, (F*16)(*value))
        for name in ('normal_matrix', 'env_mat'):
            fn('glUniformMatrix3fv', None, I, I, C.c_ubyte, P)(
                slot(name), 1, 0, (F*9)(1,0,0,0,1,0,0,0,1))
        joints = (F*24)(1,0,0,.03, 0,1,0,.05, 0,0,1,.11, 1,0,0,-.17, 0,1,0,.06, 0,0,1,-.12)
        for name in ('matrixPalette', 'motionPalette'):
            fn('glUniformMatrix3x4fv', None, I, I, C.c_ubyte, P)(slot(name+'[0]'), 2, 0, joints)
        if motion:
            integer(slot('motionValid'), 2)
            fn('glUniform1ui', None, I, U)(slot('motionKey'), 0x100001)
            two(slot('motionSize'), WIDTH, HEIGHT)
            for image in images:
                fn('glClearTexImage', None, U, I, U, U, P)(image, 0, RED_INT, UINT, C.byref(U(0xffffffff)))
            barrier(0x20)
        switch(FRAMEBUFFER, fbos[0])
        viewport(0, 0, *size)
        fn('glClearBufferfv', None, U, I, P)(0x1800, 0, (F*4)(-9., -9., -9., -9.))
        draw(4, 0, 6)
        result = []
        if motion:
            barrier(0x120)
            for image in images:
                values = (U*(WIDTH*HEIGHT))()
                read(image, 0, RED_INT, UINT, C.sizeof(values), values)
                assert any(x != 0xffffffff for x in values)
                result.append(bytes(values))
        use(reader)
        bind(0, frame)
        switch(FRAMEBUFFER, fbos[1])
        viewport(0, 0, *wide)
        draw(4, 0, 3)
        values = (F*(WIDTH*HEIGHT*lanes*4))()
        read(copy, 0, RGBA, FLOAT, C.sizeof(values), values)
        assert not fn('glGetError', U)()
        assert all(map(math.isfinite, values))
        assert -9. in values and any(x != -9. for x in values)
        return values, result

    cases = [(0., 0., 0., 0), (.81, .67, 0., 1), (.89, .73, 1., 0), (.68, 0., 0., 0), (0., .74, .19, 1)]
    total = 0
    failures = []
    features = ('HAS_SKIN', 'HAS_NORMAL_MAP', 'HAS_SPECULAR_MAP', 'HAS_SUN_SHADOW')
    for enabled in product((False, True), repeat=len(features)):
        base = tuple(name for name, on in zip(features, enabled) if on)
        for stochastic, motion in ((False, False), (True, False), (True, True)):
            flags = base + (('ALPHA_STOCHASTIC',) if stochastic else ())
            programs = [linked(c, flags, motion) for c in (False, True)]
            for mode in ((1,) if motion else (1, 2, 3) if stochastic else (0,)):
                for case in cases:
                    (a, old_images), (b, new_images) = [render(p, case, mode, motion) for p in programs]
                    total += WIDTH*HEIGHT*lanes
                    if bytes(a) != bytes(b) or old_images != new_images:
                        delta = max(abs(x-y) for x, y in zip(a, b))
                        failures.append((flags, motion, mode, case, delta, old_images != new_images))
            for prog in programs:
                fn('glDeleteProgram', None, U)(prog)
    print('Compared', total, 'blended material, stochastic and motion samples')
    assert not failures, (len(failures), failures[:8])


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('These controls require Python assertions')
    from renderer_ui_gl import run
    run(compare)
