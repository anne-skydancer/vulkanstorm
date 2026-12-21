# SPDX-License-Identifier: GPL-3.0-or-later
"""Pair viewer interface shaders on GL 4.6 core. Windows uses NumPy, Linux uses SDL2."""
import ctypes as C
from functools import lru_cache
import math
from pathlib import Path
from random import Random
import re
import sys

SCRIPTS = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(SCRIPTS), str(SCRIPTS / 'perf')]
from shaders import user_interface as ui

if not __debug__:
    raise RuntimeError('Run without -O so context and rendering assertions are enabled')

I, P, S, U, F = C.c_int, C.c_void_p, C.c_ssize_t, C.c_uint, C.c_float
VERTEX, FRAGMENT, FLOAT, RGBA, RGBA32F = 0x8B31, 0x8B30, 0x1406, 0x1908, 0x8814
ATTACHMENT, FRAMEBUFFER = 0x8CE0, 0x8D40
SHAPE = (237, 135)
PIXELS = math.prod(SHAPE)
KINDS = {'V': VERTEX, 'F': FRAGMENT, 'G': 0x8DD9}
LEGACY = ('#version 420\n#define GBUFFER_FLAG_SKIP_ATMOS 0.0\n#define GBUFFER_FLAG_HAS_PBR 0.67\n'
          '#define MAX_JOINTS_PER_MESH_OBJECT 110\n')


if sys.platform == 'win32':
    from slang_gbuffer import fn, run
else:
    sdl = C.CDLL('libSDL2-2.0.so.0')
    sdl.SDL_GL_GetProcAddress.restype = P
    sdl.SDL_CreateWindow.restype = P
    sdl.SDL_GL_CreateContext.restype = P
    sdl.SDL_GetError.restype = C.c_char_p

    def fn(name, result, *params):
        addr = sdl.SDL_GL_GetProcAddress(name.encode())
        assert addr, name
        return C.CFUNCTYPE(result, *params)(addr)

    def run(compare):
        assert sdl.SDL_Init(0x20) == 0, sdl.SDL_GetError()
        for attribute, value in ((17, 4), (18, 6), (21, 1)):  # major, minor, core
            assert sdl.SDL_GL_SetAttribute(attribute, value) == 0
        window = P(sdl.SDL_CreateWindow(b'UI shader comparison', 0, 0, 64, 64, 0x0A))  # hidden OpenGL
        assert window, sdl.SDL_GetError()
        context = P(sdl.SDL_GL_CreateContext(window))
        assert context, sdl.SDL_GetError()
        try:
            compare()
        finally:
            sdl.SDL_GL_DeleteContext(context)
            sdl.SDL_DestroyWindow(window)
            sdl.SDL_Quit()


fn = lru_cache(None)(fn)


def program(parts):
    def status(what, handle, token):
        valid = I()
        fn('glGet' + what + 'iv', None, U, U, P)(handle, token, C.byref(valid))
        if not valid:
            log = C.create_string_buffer(8192)
            fn('glGet' + what + 'InfoLog', None, U, I, P, P)(handle, len(log), None, log)
            raise AssertionError(log.value.decode())

    linked = fn('glCreateProgram', U)()
    for kind, text in parts:
        shader = fn('glCreateShader', U, U)(kind)
        src = C.c_char_p(text.encode())
        fn('glShaderSource', None, U, I, P, P)(shader, 1, C.byref(src), None)
        fn('glCompileShader', None, U)(shader)
        status('Shader', shader, 0x8B81)
        fn('glAttachShader', None, U, U)(linked, shader)
        fn('glDeleteShader', None, U)(shader)
    fn('glLinkProgram', None, U)(linked)
    status('Program', linked, 0x8B82)
    return linked


def original(stage):
    base = ui.CLASS1 if stage not in ('irradianceGenF', 'reflectionprobeV', 'reflectionprobeF') else ui.CLASS1.parent / 'class2'
    name = stage if '/' in stage else 'interface/' + stage
    src = (base / (name + '.glsl')).read_text(encoding='utf-8')
    if stage == 'pbrTerrainBakeF':
        # Link just the actual terrain weights function. Other terrain helpers
        # depend on samplers and features this interface program never calls.
        lib = (ui.CLASS1 / 'deferred/pbrterrainUtilF.glsl').read_text(encoding='utf-8')
        defines = re.findall(r'^#define (?:TERRAIN_RAMP_MIX_THRESHOLD|MIX_[XYZW]) .+$', lib, re.M)
        func = re.search(r'TerrainMix get_terrain_mix_weights\(.*?^\}', lib, re.S | re.M)
        assert func and len(defines) == 5
        src += '\n' + '\n'.join(defines) + '\n' + func[0] + '\n'
    return src


def probe_helpers(enabled):
    """Extract the original camera and debug functions from the two separately linked helpers."""
    def functions(src, names):
        return ''.join(re.search(r'^\w+ ' + name + r'\(.*?^\}', src, re.M | re.S)[0] + '\n' for name in names)

    lib = ui.CLASS1.parent / ('class3' if enabled else 'class2') / 'deferred/reflectionProbeF.glsl'
    src = lib.read_text(encoding='utf-8')
    common = (ui.CLASS1 / 'deferred/deferredUtil.glsl').read_text(encoding='utf-8')
    helper = 'uniform sampler2D depthMap;\nuniform mat4 inv_proj;\n'
    helper += functions(common, ('getScreenCoordinate', 'getDepth', 'getPositionWithNDC', 'getPositionWithDepth'))
    if enabled:
        helper += src[src.index('#define MAX_REFMAP_COUNT'):src.index('// Inputs')]
        helper += functions(src, ('sphereIntersectDebug', 'debugBoxCol', 'boxIntersectionDebug',
                                  'boxIntersectDebug', 'debugTapRefMap'))
    return helper + functions(src, ('sampleReflectionProbesDebug',))


def link(stages, flags, generated, mutation=None):
    header = LEGACY + ''.join(f'#define {k} {v}\n' for k, v in flags.items())
    sources = []
    for step in stages:
        if generated:
            src = (ui.OUTPUT / (step + '.glsl')).read_text(encoding='utf-8')
            text = ui.specialize(src, flags)
            if mutation and step == stages[-1]:
                assert text.count(mutation[0]) == 1
                text = text.replace(*mutation)
        else:
            text = header + original(step)
        sources.append((KINDS[step[-1]], text))
    if 'HAS_SKIN' in flags or stages[0] == 'occlusionSkinnedV':
        skin = ui.CLASS1 / 'slang/world/objectSkinV.glsl'
        sources.append((VERTEX, skin.read_text(encoding='utf-8') if generated else header + original('avatar/objectSkinV')))
    if stages[-1] == 'reflectionprobeF':
        sources.append((FRAGMENT, header + probe_helpers('UI_PROBE_DEBUG' in flags)))
    return program(sources)


def interface(shader):
    result = {}
    for what, name in ((0x8B89, 'Attrib'), (0x8B86, 'Uniform')):
        n = I()
        fn('glGetProgramiv', None, U, U, P)(shader, what, C.byref(n))
        get = fn('glGetActive' + name, None, U, U, I, P, P, P, P)
        for i in range(n.value):
            buf, size, kind = C.create_string_buffer(256), I(), U()
            get(shader, i, len(buf), None, C.byref(size), C.byref(kind), buf)
            result[name, buf.value.decode()] = (size.value, kind.value)
    return result


def geometry():
    vertices = []
    for i, (x, y) in enumerate(((-1, -1), (1, -1), (1, 1), (-1, -1), (-1, 1), (1, 1))):
        u, v = (x + 1) / 2, (y + 1) / 2
        vertices.extend((x, y, .21*x - .13*y, .7 + .25*x, .4 + .25*y, .23, 1 if i < 3 else .72 - .21*x,
                         .24*x, .29*y, .83, 1, .07, -.15*x, 1 if i < 3 else -1,
                         u, v, v, 1-u, 1-u, 1-v, .5 + .25*u, 1.5 - .25*u, 0, 0))
    data = (F * len(vertices))(*vertices)
    vao, vbo = U(), U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glCreateBuffers', None, I, P)(1, C.byref(vbo))
    fn('glNamedBufferStorage', None, U, S, P, U)(vbo, C.sizeof(data), data, 0)
    fn('glVertexArrayVertexBuffer', None, U, U, U, S, I)(vao, 0, vbo, 0, C.sizeof(data)//6)
    return vao, vbo


def bind_geometry(shader, vao):
    fn('glBindVertexArray', None, U)(vao)
    offset = 0
    for name, size in (('position', 3), ('diffuse_color', 4), ('normal', 3), ('tangent', 4),
                       ('texcoord0', 2), ('texcoord1', 2), ('texcoord2', 2), ('weight4', 4)):
        loc = fn('glGetAttribLocation', I, U, C.c_char_p)(shader, name.encode())
        if loc >= 0:
            fn('glVertexArrayAttribFormat', None, U, U, I, U, C.c_ubyte, U)(vao, loc, size, FLOAT, 0, offset)
            fn('glVertexArrayAttribBinding', None, U, U, U)(vao, loc, 0)
            fn('glEnableVertexArrayAttrib', None, U, U)(vao, loc)
        offset += size * 4


def texture(fmt, shape, seed=None):
    tex = U()
    fn('glCreateTextures', None, U, I, P)(0x0DE1, 1, C.byref(tex))
    levels = max(shape).bit_length() if seed else 1
    fn('glTextureStorage2D', None, U, I, U, I, I)(tex, levels, fmt, *shape)
    if seed:
        rng = Random(seed)
        pixels = (F * (4 * math.prod(shape)))()
        for i in range(math.prod(shape)):
            pixels[4*i:4*i+4] = (rng.random(), rng.random(), rng.random(), (.5, .25, .75, rng.random())[i % 4])
        fn('glTextureSubImage2D', None, U, I, I, I, I, I, U, U, P)(tex, 0, 0, 0, *shape, RGBA, FLOAT, pixels)
        fn('glGenerateTextureMipmap', None, U)(tex)
        fn('glTextureParameteri', None, U, U, I)(tex, 0x2802, 0x8370)
    return tex.value


def cube():
    handle = U()
    fn('glCreateTextures', None, U, I, P)(0x9009, 1, C.byref(handle))
    fn('glTextureStorage3D', None, U, I, U, I, I, I)(handle, 6, RGBA32F, 32, 32, 12)
    rng = Random(451)
    length = 12 * 32 * 32 * 4
    pixels = (F * length)(*(rng.random() for _ in range(length)))
    fn('glTextureSubImage3D', None, U, I, I, I, I, I, I, I, U, U, P)(
        handle, 0, 0, 0, 0, 32, 32, 12, RGBA, FLOAT, pixels)
    fn('glGenerateTextureMipmap', None, U)(handle)
    return handle.value


def probe_data():
    # std140 block from the class 3 helper. Use a sphere, a box and an
    # ignored automatic volume. Test both crossing and inside rays.
    data = (F * (49248 // 4))()
    data[2*16:3*16] = [3., 0, 0, 0, 0, 3., 0, 0, 0, 0, 4., 0, -.2, .5, 1.8, 1]
    data[16448//4 + 4:16448//4 + 8] = [.13, .14, -.45, .29]
    data[16448//4 + 12:16448//4 + 16] = [0, 0, 0, 2]
    ids = C.cast(data, C.POINTER(I))
    ids[24656//4 + 7] = 1
    ids[24656//4 + 11] = -1
    ids[49232//4] = 4
    handle = U()
    fn('glCreateBuffers', None, I, P)(1, C.byref(handle))
    fn('glNamedBufferStorage', None, U, S, P, U)(handle, C.sizeof(data), data, 0)
    fn('glBindBufferBase', None, U, U, U)(0x8A11, 0, handle)
    return handle


def setup(shader, vao, textures, case):
    bind_geometry(shader, vao)
    fn('glUseProgram', None, U)(shader)
    for tex in textures[:3]:
        fn('glTextureParameteri', None, U, U, I)(tex, 0x2801, 0x2600 if case == 1 else 0x2703)
        fn('glTextureParameteri', None, U, U, I)(tex, 0x2800, 0x2600 if case == 1 else 0x2601)
    loc = fn('glGetUniformLocation', I, U, C.c_char_p)
    samplers = {'diffuseMap': 0, 'tex0': 0, 'tex1': 1, 'dither_tex': 2, 'diffuseRect': 0,
                'alpha_ramp': 0, 'reflectionProbes': 3, 'depthMap': 0}
    for name, unit in samplers.items():
        slot = loc(shader, name.encode())
        if slot >= 0:
            fn('glBindTextureUnit', None, U, U)(unit, textures[unit])
            fn('glUniform1i', None, I, I)(slot, unit)
    fn('glUniform1i', None, I, I)(loc(shader, b'sourceIdx'), case & 1)
    for name, value in {
        'color': (-.2, .82, 1.24, .58), 'clip_plane': (1, .15, -.1, -.21 if case else 1),
        'direction': (.012, -.01), 'resScale': (1.3,), 'minimum_alpha': ((0, .5, .82)[case],),
        'tint': (.8,), 'alpha_scale': (.67,), 'ambiance': (.25,), 'tolerance': ((0, 1.4, 1.7)[case],),
        'dither_scale': (.55,), 'dither_scale_s': (.7,), 'dither_scale_t': (-.8,),
        'box_center': (.08, -.04, .1), 'box_size': (.66, .7, .52), 'debug_normal_draw_length': (.55,),
        'max_probe_lod': (5,), 'mipLevel': ((0, 2.5, 5)[case],), 'probe_strength': (.62,),
    }.items():
        fn(f'glUniform{len(value)}fv', None, I, I, P)(loc(shader, name.encode()), 1, (F * len(value))(*value))
    for name in ('modelview_matrix', 'projection_matrix', 'modelview_projection_matrix', 'texture_matrix0', 'inv_proj'):
        mat = (F * 16)(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1)
        if name == 'texture_matrix0':
            if case:
                mat[0:2] = (.51, -.18)
                mat[4:6] = (.11, .77)
                mat[12:14] = (.04, .19)
        elif name == 'inv_proj':
            mat[14] = -.72
            mat[0] += .35 * case
        elif name == 'projection_matrix':
            mat[1] = -.12
            mat[4] = .08
        else:
            mat[0], mat[5], mat[14] = .71, .76, .2
        fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)(loc(shader, name.encode()), 1, 0, mat)
    joints = (F * 24)(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0,
                      .92, .36, 0, -.12, -.36, .92, 0, .11, 0, 0, 1, .33)
    fn('glUniformMatrix3x4fv', None, I, I, C.c_ubyte, P)(loc(shader, b'matrixPalette'), 2, 0, joints)


def target(count):
    formats = (RGBA32F,) if count == 1 else (0x8058, 0x8058, 0x805B, 0x881B)[:count]
    fbo = U()
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(fbo))
    fn('glBindFramebuffer', None, U, U)(FRAMEBUFFER, fbo)
    slots = (U * count)(*range(ATTACHMENT, ATTACHMENT + count))
    images = (U * (count + 1))(*(texture(fmt, SHAPE) for fmt in (*formats, 0x81A6)))
    for slot, tex in zip((*slots, 0x8D00), images):
        fn('glNamedFramebufferTexture', None, U, U, U, I)(fbo, slot, tex, 0)
    fn('glNamedFramebufferDrawBuffers', None, U, I, P)(fbo, count, slots)
    assert fn('glCheckFramebufferStatus', U, U)(FRAMEBUFFER) == 0x8CD5
    fn('glViewport', None, I, I, I, I)(0, 0, *SHAPE)
    return fbo, images


def capture(count):
    clear = fn('glClearBufferfv', None, U, I, P)
    for slot in range(count):
        clear(0x1800, slot, (F * 4)(.88, .99, .66, .12))
    clear(0x1801, 0, (F * 1)(1))
    fn('glDrawArrays', None, U, I, I)(4, 0, 6)
    read = fn('glReadPixels', None, I, I, I, I, U, U, P)
    depth = (F * PIXELS)()
    read(0, 0, *SHAPE, 0x1902, FLOAT, depth)
    colors = []
    for slot in range(count):
        values = (F * (4 * PIXELS))()
        fn('glReadBuffer', None, U)(ATTACHMENT + slot)
        read(0, 0, *SHAPE, RGBA, FLOAT, values)
        colors.append(bytes(values))
    assert not fn('glGetError', U)()
    return bytes(depth), colors


def equal(a, b, label):
    if a != b:
        pairs = zip(memoryview(a).cast('f'), memoryview(b).cast('f'))
        differences = [abs(x-y) for x, y in pairs if x != y]
        assert not differences, (label, len(differences), max(differences))


def compare():
    get_string = fn('glGetString', C.c_char_p, U)
    print('Core', get_string(0x1F02).decode(), get_string(0x1F01).decode())
    mask = I()
    fn('glGetIntegerv', None, U, P)(0x9126, C.byref(mask))
    assert mask.value & 1 and get_string(0x1F02).startswith(b'4.6')
    fn('glEnable', None, U)(0x0B71)
    fn('glDepthFunc', None, U)(0x0203)
    textures = [texture(RGBA32F, (256, 128), seed) for seed in range(72, 75)] + [cube()]
    vao, vbo = geometry()
    block = probe_data()
    comparisons = controls = 0
    defects = {'alphamaskF': ('< (minimum_alpha)', '<= (minimum_alpha)'),
               'uiF': ('vertex_color *', 'vec4(1) *'),
               'clipF': ('< 0.0', '> 0.0')}
    for stages, flags in ui.program_cases():
        print(stages, flags, flush=True)
        pair = [link(stages, flags, generated) for generated in (False, True)]
        original_abi, generated_abi = map(interface, pair)
        assert original_abi == generated_abi, (original_abi.items() ^ generated_abi.items())
        mrt = stages[-1] in ('occlusionF', 'deferred/highlightF')
        count = (4 if 'HAS_EMISSIVE' in flags else 3) if mrt else 1
        fbo, images = target(count)
        written = []
        for case in range(3):
            samples = []
            for shader in pair:
                setup(shader, vao, textures, case)
                samples.append(capture(count))
            (depth, color), (new_depth, new_color) = samples
            equal(depth, new_depth, ('depth', case))
            for i, (a, b) in enumerate(zip(color, new_color)):
                equal(a, b, ('color', i, case))
                assert all(map(math.isfinite, memoryview(a).cast('f')))
            if stages[-1] == 'reflectionprobeF':
                assert any(memoryview(color[0]).cast('f')) == ('UI_PROBE_DEBUG' in flags)
            if case == 1 and stages[-1] in defects:
                faulty = link(stages, flags, True, defects[stages[-1]])
                setup(faulty, vao, textures, case)
                assert capture(count) != samples[0], ('undetected negative control', stages)
                fn('glDeleteProgram', None, U)(faulty)
                controls += 1
            written.append(sum(z < 1 for z in memoryview(depth).cast('f')))
            comparisons += 1
        assert max(written) > 0
        if stages[0] in ('alphamaskV', 'clipV', 'onetexturefilterV'):
            assert 0 < written[1] < written[0], written
        fn('glDeleteFramebuffers', None, I, P)(1, C.byref(fbo))
        fn('glDeleteTextures', None, I, P)(len(images), images)
        for shader in pair:
            fn('glDeleteProgram', None, U)(shader)
    fn('glDeleteVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glDeleteBuffers', None, I, P)(2, (U * 2)(vbo, block))
    fn('glDeleteTextures', None, I, P)(len(textures), (U * len(textures))(*textures))
    print(f'PASS {comparisons} UI draw pairs, {comparisons * PIXELS} pixels including D24, {controls} controls')


if __name__ == '__main__':
    run(compare)
