# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the posed-face mask on both generated deferred lamp receivers.

Use an empty fixed map and eight opaque posed samples at every texel. A
missing selected face makes its receiver lit. This catches omissions even
at a post-bias seam. Only the six proxy bounds change between draws.
"""
import ctypes as C
from pathlib import Path
import re
import runpy
import subprocess
import sys
from unittest.mock import patch

import numpy as np

HERE = Path(__file__).resolve().parent
VIEW = HERE.parents[1]/'indra/newview'
SOURCE = VIEW/'app_settings/shaders/class1/deferred'
WIDTH, HEIGHT = 192, 128
U, I, P, F = C.c_uint, C.c_int, C.c_void_p, C.c_float
TEX2D, ARRAY = 0x0DE1, 0x8C1A


def reconstruction():
    def function(text, signature):
        start = text.index(signature)
        return text[start:text.index('\n}', start)+2] + '\n'
    common = (SOURCE/'shadowUtil.glsl').read_text(encoding='utf-8')
    deferred = (SOURCE/'deferredUtil.glsl').read_text(encoding='utf-8')
    fit = (VIEW/'llshadowcascadefit.h').read_text(encoding='utf-8')
    constants = re.findall(r'constexpr float (SHADOW_(?:BIAS|NORMAL_OFFSET|PLANE_BIAS_MAX)_TEXELS) = ([\d.]+)f;', fit)
    assert len(constants) == 3
    defines = ''.join(f'#define {k} {v}\n' for k, v in constants)
    # Keep the actual reconstruction, geometric normal, bias and all gathers.
    code = '''#version 460 core
uniform mat4 inv_proj;
uniform vec2 screen_res;
layout(binding=1) uniform sampler2D depthMap;
layout(location=0) out vec4 result;
''' + defines
    for signature in ('float getDepth(vec2 pos_screen)', 'vec2 getScreenCoordinate(vec2 screenpos)',
                      'vec4 getPosition(vec2 pos_screen)'):
        code += function(deferred, signature)
    code += common[common.index('#define SHADOW_EDGE_REL'):common.index('#endif // !SHADOW_COMMON_NO_DEPTH')]
    code += function(common, 'vec3 shadowReceiverGeometry(')
    return code


def receiver(packet):
    source = (SOURCE/('packetLampF.glsl' if packet else 'proxyLampF.glsl')).read_text(encoding='utf-8')
    code = reconstruction() + source + '''
void main()
{
    vec2 uv = gl_FragCoord.xy / screen_res;
    vec3 pos = getPosition(uv).xyz;
    vec3 normal = normalize(vec3(uv*2.0-1.0, 0.1));
    result = vec4(vec3(sampleLampCube(pos, normal, uv, 1.0)), 1.0);
}
'''
    vert = '''#version 460 core
flat out int lampOffset;
void main()
{
    lampOffset = 0;
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p*2.-1.,0.,1.);
}
'''
    return [(0x8B31, vert), (0x8B30, code)]


def contacts(ctx, depth, out):
    """Keep the original visibility fixed to isolate the contact contribution."""
    fn = ctx['fn']
    fragment = (SOURCE/'lampContactF.glsl').read_text(encoding='utf-8')
    for packet in (False, True):
        kind = 'vec3' if packet else 'float'
        base = 'original' if packet else 'original.r'
        entry = reconstruction() + f'''
uniform vec3 original;
{kind} sampleProjectorShadow(vec3 p, vec3 n, vec2 uv) {{ return {base}; }}
{kind} sampleLampWithContact(vec3 p, vec3 n, vec2 uv);
void main()
{{
    vec2 uv = gl_FragCoord.xy / screen_res;
    result = vec4(vec3(sampleLampWithContact(getPosition(uv).xyz, vec3(0,0,1), uv)), 1.0);
}}
'''
        header = '#version 460 core\n#define sampleProjectorShadow sampleLampWithContact\n'
        if packet:
            header += '#define PACKET_LAMP 1\n'
        program = ctx['program']([receiver(packet)[0], (0x8B30, entry), (0x8B30, header + fragment)])
        ctx['use'](program)

        def slot(name):
            loc = fn('glGetUniformLocation', I, U, C.c_char_p)(program, name.encode())
            assert loc >= 0, name
            return loc
        fn('glUniform2f', None, I, F, F)(slot('screen_res'), WIDTH, HEIGHT)
        uniform3 = fn('glUniform3f', None, I, F, F, F)
        colour = np.array([.8, .4, .2] if packet else [.8]*3, np.float32)

        def draw(height, z=4., facing=2., reach=128., visibility=colour):
            # A flat receiver and a 15 mm strip, three pixels across.
            scene = np.full((HEIGHT, WIDTH), .5, np.float32)
            scene[:, 104:107] -= .5 * height
            fn('glTextureSubImage2D', None, U, I, I, I, I, I, U, U, P)(
                depth, 0, 0, 0, WIDTH, HEIGHT, 0x1903, 0x1406, scene.ctypes.data)
            inv = np.diag([WIDTH*.0025, HEIGHT*.0025, -1., 1.])
            inv[2, 3] = -z
            for name, mat in (('inv_proj', inv), ('projection_matrix', np.linalg.inv(inv))):
                data = np.ascontiguousarray(mat.T, np.float32)
                fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)(slot(name), 1, 0, data.ctypes.data)
            uniform3(slot('original'), *visibility)
            fn('glUniform1f', None, I, F)(slot('spot_shadow_reach'), reach)
            origin = [3., 0., facing-z]
            if packet:
                fn('glUniform4f', None, I, F, F, F, F)(slot('lampData[9]'), *origin, 0.)
            else:
                uniform3(slot('proj_shadow_origin'), *origin)
            fn('glDrawArrays', None, U, I, I)(4, 0, 3)
            image = np.empty((HEIGHT, WIDTH, 4), np.float32)
            fn('glGetTextureImage', None, U, I, U, U, I, P)(
                out, 0, 0x1908, 0x1406, image.nbytes, image.ctypes.data)
            assert not fn('glGetError', U)()
            return image[:, :, :3]

        for control in (draw(0.), draw(.6), draw(.07, z=19.), draw(.07, facing=.1),
                        draw(.07, reach=3.)):
            assert (control == colour).all()
        assert not draw(.07, visibility=np.zeros(3)).any()
        shadow = draw(.07)
        assert np.array_equal(shadow, draw(.07))
        assert (shadow[:, :90] == colour).all() and (shadow[:, 104:] == colour).all()
        ratio = shadow / colour
        assert np.allclose(ratio, ratio[:, :, :1]) and .149 <= ratio.min() < .20
        assert (ratio[:, 95:104, 0] < .5).sum() > HEIGHT * 4
        print('packet' if packet else 'scalar', 'contact strip, tint, distance, grazing and flat controls passed')
        fn('glDeleteProgram', None, U)(program)


def scenes():
    rng = np.random.default_rng(42)
    for j in range(120):
        # Include asymmetric frusta, reflected views, lamps inside the
        # view, the near-eye fallback and tangencies on every side plane.
        scale = np.float32((.65, 1., 1.8)[j % 3])
        p = np.zeros((4, 4), np.float32)
        p[0, 0], p[1, 1] = scale, 1.5*scale
        p[2, 2], p[2, 3], p[3, 2] = -1.001, -.10005, -1
        if j & 4:
            p[:2, 2] = [.18, -.12]
        axis = j % 2
        z = 2 if j % 10 == 0 else 8
        origin = np.array([0., 0., -z], np.float32)
        side = 1 if j & 2 else -1
        origin[axis] = z*(side*1.3+p[axis, 2])/p[axis, axis]
        if j % 10 == 0:
            origin[axis] = 0
        m = np.eye(4, dtype=np.float32)
        if j % 5:
            m[:3, :3] = np.linalg.qr(rng.normal(size=(3, 3)))[0]
        if j & 8:
            m[:, 0] *= -1
        m[:3, 3] = -m[:3, :3] @ origin
        yield p, m, origin, 4.


def check(exe):
    cases = list(scenes())
    queries = ['faces ' + ' '.join(map(str, [*p.T.flat, *m.T.flat, far])) for p, m, _, far in cases]
    masks = list(map(int, subprocess.check_output([exe, '--stream'], text=True,
                                                  input='\n'.join(queries)+'\n').split()))
    assert len(masks) == len(cases) and any(m != 63 for m in masks)
    with patch.object(sys, 'argv', ['gl_test_context.py']):
        ctx = runpy.run_path(str(HERE.parent/'perf/gl_test_context.py'))
    fn = ctx['fn']
    vao, fb = U(), U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glBindVertexArray', None, U)(vao)
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(fb))
    fn('glBindFramebuffer', None, U, U)(0x8D40, fb)
    fn('glViewport', None, I, I, I, I)(0, 0, WIDTH, HEIGHT)
    textures = (U*4)()
    create = fn('glCreateTextures', None, U, I, P)
    create(TEX2D, 3, textures)
    create(ARRAY, 1, C.byref(textures, 3*C.sizeof(U)))
    fixed, depth, out, posed = textures
    storage = fn('glTextureStorage2D', None, U, I, U, I, I)
    storage(fixed, 1, 0x8CAC, 544, 544)
    storage(depth, 1, 0x822E, WIDTH, HEIGHT)
    storage(out, 1, 0x8814, WIDTH, HEIGHT)
    fn('glTextureStorage3D', None, U, I, U, I, I, I)(posed, 1, 0x8236, 544, 544, 6)
    clear = fn('glClearTexImage', None, U, I, U, U, P)
    clear(fixed, 0, 0x1902, 0x1406, C.byref(F(1)))
    clear(posed, 0, 0x8D94, 0x1405, C.byref(U(8 << 24)))
    for unit, texture in ((0, fixed), (1, depth), (23, posed)):
        for key in (0x2800, 0x2801):
            fn('glTextureParameteri', None, U, U, I)(texture, key, 0x2600)
        fn('glBindTextureUnit', None, U, U)(unit, texture)
    fn('glNamedFramebufferTexture', None, U, U, U, I)(fb, 0x8CE0, out, 0)
    assert fn('glCheckNamedFramebufferStatus', U, U, U)(fb, 0x8D40) == 0x8CD5
    y, x = np.indices((HEIGHT, WIDTH))
    distance = 6. + ((x//3 + y//7) % 17)*.25
    values = np.asarray(.5*(1. + 1.001 - .10005/distance), np.float32)
    fn('glTextureSubImage2D', None, U, I, I, I, I, I, U, U, P)(
        depth, 0, 0, 0, WIDTH, HEIGHT, 0x1903, 0x1406, values.ctypes.data)
    matrix = fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)
    put = fn('glUniform4fv', None, I, I, P)
    get = fn('glGetUniformLocation', I, U, C.c_char_p)
    pixels = np.empty((2, HEIGHT, WIDTH, 4), np.float32)
    for packet in (False, True):
        program = ctx['program'](receiver(packet))
        ctx['use'](program)

        def loc(name):
            slot = get(program, name.encode())
            assert slot >= 0, name
            return slot

        fn('glUniform2f', None, I, F, F)(loc('screen_res'), WIDTH, HEIGHT)
        covered = 0
        for (p, m, origin, far), mask in zip(cases, masks, strict=True):
            inv = np.ascontiguousarray(np.linalg.inv(p).T, np.float32)
            matrix(loc('inv_proj'), 1, 0, inv.ctypes.data)
            data = np.zeros((44, 4), np.float32)
            data[2, 2:] = [.00805, far]
            data[3:7] = m.T
            data[7, 3] = 1/544
            data[8] = [-1, .05, far, 16]
            data[9, :3] = origin
            data[9, 3] = sum(i << (3*i) for i in range(6))
            data[10:16, 2:] = [544, 512]
            if not packet:
                matrix(loc('proj_shadow_matrix'), 1, 0, data[3:].ctypes.data)
                put(loc('proj_shadow_grid'), 1, data[8:].ctypes.data)
                put(loc('proj_shadow_tile'), 1, data[7:].ctypes.data)
                put(loc('proj_shadow_cells[0]'), 16, data[10:].ctypes.data)
                fn('glUniform3f', None, I, F, F, F)(loc('proj_shadow_origin'), *origin)
                fn('glUniform2f', None, I, F, F)(loc('proj_shadow_light_size'), .00805, .00805)
                fn('glUniform1f', None, I, F)(loc('proxyFar'), far)
            for variant, faces in enumerate((63, mask)):
                bounds = np.array([[0, 0, 544, 544] if faces & (1 << f) else [0]*4
                                   for f in range(6)], np.int32)
                if packet:
                    data[26:32] = bounds
                    put(loc('lampData[0]'), 44, data.ctypes.data)
                else:
                    fn('glUniform4iv', None, I, I, P)(loc('proxyBounds[0]'), 6, bounds.ctypes.data)
                fn('glDrawArrays', None, U, I, I)(4, 0, 3)
                fn('glGetTextureImage', None, U, I, U, U, I, P)(
                    out, 0, 0x1908, 0x1406, pixels[variant].nbytes, pixels[variant].ctypes.data)
                assert not fn('glGetError', U)()
            assert np.isfinite(pixels).all() and (pixels[0].view('u4') == pixels[1].view('u4')).all()
            if mask != 63:
                covered += int((pixels[0, ..., 0] < .5).sum())
        assert covered > 10000
        print('packet' if packet else 'scalar', len(masks)*WIDTH*HEIGHT, 'pixels,',
              covered, 'shadowed with reduced masks,', sum(6-m.bit_count() for m in masks),
              'of', len(masks)*6, 'unneeded faces omitted, no differences')
    contacts(ctx, depth, out)
