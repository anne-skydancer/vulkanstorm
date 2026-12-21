# SPDX-License-Identifier: GPL-3.0-or-later
"""GL 4.6 core tests of the fused opacity producer and temporal consumer.

Run python -B scripts/tests/alpha_motion_gl.py on Windows. The 14 viewer
alpha surfaces are linked with stand-ins for illumination and clipping.
Use real D24 and RG16F x8, including one-lane depth and skinning controls.
"""
import ast
import ctypes as C
from pathlib import Path
import re
import sys

import numpy as np

PERF = Path(__file__).resolve().parents[1] / 'perf'
sys.path.insert(0, str(PERF))
from slang_gbuffer import (I, P, F, S, U, ATTACHMENT, FRAMEBUFFER, VERTEX, FRAGMENT,
                           ROOT, RGBA, RGBA32F, D24, FLOAT, fn, program, use, location, run)
from slang_copy import texture

W, H = 128, 32
MS, TEX, R32UI, UINT, RED_INT = 0x9100, 0x0de1, 0x8236, 0x1405, 0x8d94
BLEND, DEPTH, MASK, WRITE = 0x0be2, 0x0b71, 0xffffffff, 0x88ba
RG16F, RGBA16F = 0x822f, 0x881a
KEY = 0x100001
VS = """#version 420
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p*2-1, 0, 1);
}
"""
MODE = "#define main alpha_motion_surface\n#define alpha_stochastic_mask alpha_motion_mask\n"


def command(*signature):
    # SDL resolves entry points only once the context is current.
    return lambda *args: fn(*signature)(*args)


ATTR = command('glGetAttribLocation', I, U, C.c_char_p)
LOC = command('glGetUniformLocation', I, U, C.c_char_p)
IMAGE = command('glBindImageTexture', None, U, U, I, C.c_ubyte, I, U, U)
CLEAR = command('glClearTexImage', None, U, I, U, U, P)
DRAW = command('glDrawArrays', None, U, I, I)
BIND = command('glBindTextureUnit', None, U, U)
SWITCH = command('glBindFramebuffer', None, U, U)
UNIFORM = command('glUniform1i', None, I, I)
ENABLE = command('glEnable', None, U)
DISABLE = command('glDisable', None, U)
DEPTH_WRITE = command('glDepthMask', None, C.c_ubyte)
ERROR = command('glGetError', U)


def source(name):
    return (ROOT / 'deferred' / (name + '.glsl')).read_text(encoding='utf-8')


def surface(family, skin, motion=True):
    defs = ['ALPHA_STOCHASTIC', 'MAX_JOINTS_PER_MESH_OBJECT 110', 'DIFFUSE_ALPHA_MODE 1',
            'DIFFUSE_ALPHA_MODE_BLEND 1', 'DIFFUSE_ALPHA_MODE_MASK 2', 'DIFFUSE_ALPHA_MODE_EMISSIVE 3',
            'DIFFUSE_ALPHA_MODE_NONE 0', 'USE_VERTEX_COLOR']
    if skin:
        defs.append('HAS_SKIN')
    if family == 'fullbright':
        name, level = family, 1
        defs += ['HAS_ALPHA_MASK', 'IS_ALPHA', 'HAS_DIFFUSE_LOOKUP']
    elif family in ('pbralpha', 'alpha'):
        name, level = family, 2
        if family == 'alpha':
            defs += ['HAS_ALPHA_MASK', 'USE_INDEXED_TEX', 'HAS_DIFFUSE_LOOKUP']
        else:
            defs += ['HAS_NORMAL_MAP', 'HAS_SPECULAR_MAP', 'HAS_EMISSIVE_MAP']
    else:
        name, level = 'material', 3
        defs.append('HAS_ALPHA_MASK')
        if family & 8:
            defs.append('HAS_NORMAL_MAP')
        if family & 4:
            defs.append('HAS_SPECULAR_MAP')
    prefix = '#version 420\n' + ''.join('#define ' + d + ('\n' if ' ' in d else ' 1\n') for d in defs)
    main = prefix + (MODE if motion else '')
    fs = (ROOT.parent / f'class{level}/deferred/{name}F.glsl').read_text(encoding='utf-8')
    lookup = ''
    if 'HAS_DIFFUSE_LOOKUP' in defs:
        lookup = ('uniform sampler2D tex0, tex1; flat in int vary_texture_index;\n'
                  'vec4 diffuseLookup(vec2 uv) { return vary_texture_index == 0 ? '
                  'texture(tex0, uv) : texture(tex1, uv); }\n')
    fs = fs.replace('/*[EXTRA_CODE_HERE]*/', main[len('#version 420\n'):] + lookup)
    stages = [(VERTEX, main + source(name + 'V')), (FRAGMENT, '#version 420\n' + fs),
              (FRAGMENT, STUBS), (FRAGMENT, '#version 420\n' + source('alphaStochasticF')),
              (FRAGMENT, '#version 420\n' + source('stochasticSampleF'))]
    if skin:
        stages.append((VERTEX, prefix + (ROOT / 'avatar/objectSkinV.glsl').read_text()))
    if name == 'pbralpha':
        stages.append((VERTEX, prefix + source('textureUtilV')))
    if lookup:
        stages.append((VERTEX, prefix + (ROOT / 'objects/indexedTextureV.glsl').read_text()))
    if name == 'fullbright':
        stages.append((VERTEX, '#version 420\nvoid calcAtmospherics(vec3 v) {}'))
    if motion:
        stages += [(VERTEX, main + source('alphaStochasticMotionV')),
                   (FRAGMENT, (ROOT / 'slang/motion/alphaMotionF.glsl').read_text())]
    return program(stages)


def shaders():
    global STUBS
    inputs = ast.parse((PERF / 'test_alpha_stochastic.py').read_text(encoding='utf-8'))
    STUBS = next(ast.literal_eval(s.value) for s in inputs.body if isinstance(s, ast.Assign)
                 and getattr(s.targets[0], 'id', '') == 'MATERIAL_STUBS')
    STUBS += """void calcAtmosphericVars(vec3 p, vec3 l, float a, out vec3 s, out vec3 b,
                        out vec3 d, out vec3 t) { s=b=d=t=vec3(1); }
"""
    pbr = (ROOT.parent / 'class2/deferred/pbralphaF.glsl').read_text()
    for name in ('calcDiffuseSpecular', 'sampleReflectionProbes', 'pbrBaseLight',
                 'pbrCalcPointLightOrSpotLight', 'calcLegacyDistanceAttenuation'):
        prototype = re.search(r'(?:void|float|vec3) ' + name + r'\([^;]+\)', pbr).group()
        kind = prototype.split()[0]
        STUBS += prototype + (' {}\n' if kind == 'void' else f' {{ return {kind}(0); }}\n')
    programs = {}
    for family in ('fullbright', 'alpha', 'pbralpha', 1, 5, 9, 13):
        for rig in (False, True):
            ordinary, motion = (surface(family, rig, m) for m in (False, True))
            for name in ('position', 'weight4', 'normal', 'diffuse_color', 'texcoord0', 'texcoord1',
                         'texcoord2', 'texture_index', 'tangent'):
                assert (ATTR(ordinary, name.encode()) >= 0) == (ATTR(motion, name.encode()) >= 0), (family, name)
            for name in ('motionKey', 'motionValid', 'motionProjection', 'motionModelView',
                         'motionSize', 'stoch_masks', 'st_mode'):
                assert location(motion, name) >= 0, name
            assert (LOC(motion, b'motionPalette[0]') >= 0) == rig
            programs[family, rig] = ordinary, motion
    print('PASS 14 original and 14 fused alpha links, matching attribute sets')
    blend = program([(VERTEX, VS),
                     (FRAGMENT, '#version 420\n#define ALPHA_MOTION 1\n' + source('alphaStochasticResolveF')),
                     (FRAGMENT, '#version 420\n' + source('stochasticResolveUtilF'))])
    return programs, blend


def multisample(fmt):
    name = U()
    fn('glCreateTextures', None, U, I, P)(MS, 1, C.byref(name))
    fn('glTextureStorage2DMultisample', None, U, I, U, I, I, C.c_ubyte)(name, 8, fmt, W, H, 1)
    return name.value


def motion_image(fmt):
    # Match LLStochasticEngine::newTexture2D, including mutable storage.
    name = U()
    fn('glGenTextures', None, I, P)(1, C.byref(name))
    bind = fn('glBindTexture', None, U, U)
    bind(TEX, name)
    fn('glTexImage2D', None, U, I, I, I, I, I, U, U, P)(
        TEX, 0, fmt, W, H, 0, RED_INT if fmt == R32UI else 0x1902, UINT, None)
    for param, value in ((0x2800, 0x2600), (0x2801, 0x2600), (0x813d, 0)):
        fn('glTexParameteri', None, U, U, I)(TEX, param, value)
    bind(TEX, 0)
    assert not ERROR()
    return name.value


def target(colors, depth=None):
    fbo = U()
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(fbo))
    attach = fn('glNamedFramebufferTexture', None, U, U, U, I)
    slots = (U * len(colors))()
    for i, image in enumerate(colors):
        slots[i] = ATTACHMENT + i
        attach(fbo, slots[i], image, 0)
    if depth:
        attach(fbo, 0x8d00, depth, 0)
    fn('glNamedFramebufferDrawBuffers', None, U, I, P)(fbo, len(colors), slots)
    assert fn('glCheckNamedFramebufferStatus', U, U, U)(fbo, FRAMEBUFFER) == 0x8cd5
    return fbo


class Trial:
    def __init__(self):
        self.programs, self.resolve = shaders()
        self.reader = U()
        fn('glCreateFramebuffers', None, I, P)(1, C.byref(self.reader))
        self.extent = [motion_image(R32UI) for _ in range(4)]
        for i, image in enumerate(self.extent, 1):
            IMAGE(i, image, 0, 0, 0, WRITE, R32UI)
        self.white = texture(RGBA32F, (1, 1), pixels=(F * 4)(1, 1, 1, 1))
        self.trans = multisample(RG16F)
        self.main = target([self.trans], multisample(D24))
        self.raw = [texture(RGBA32F, (W, H)) for _ in range(4)]
        self.output = target(self.raw)
        self.lanes = program([(VERTEX, VS), (FRAGMENT, """#version 460
layout(binding=10) uniform sampler2DMS samples;
out vec4 result[4];
void main() {
    ivec2 px=ivec2(gl_FragCoord.xy);
    for(int i=0; i<4; ++i)
        result[i]=vec4(texelFetch(samples, px, i*2).rg, texelFetch(samples, px, i*2+1).rg);
}
""")])
        self.one = program([(VERTEX, VS), (FRAGMENT, """#version 460
void main() { gl_FragDepth = gl_SampleID == 7 ? .75 : .25; }
""")])
        self.current, self.aux, self.history, self.extra, self.mask = (
            texture(RGBA16F, (W, H)) for _ in range(5))
        self.depth, self.old_depth = (motion_image(D24) for _ in range(2))
        self.blended, self.left = (texture(RGBA16F, (W, H)) for _ in range(2))
        self.temporal = target([self.blended, self.left])
        self.array, self.buffer = U(), U()
        fn('glCreateVertexArrays', None, I, P)(1, C.byref(self.array))
        fn('glCreateBuffers', None, I, P)(1, C.byref(self.buffer))
        data = np.array([[-1,-1,0], [3,-1,0], [-1,3,0]], 'f4')
        fn('glNamedBufferStorage', None, U, S, P, U)(self.buffer, data.nbytes, data.ctypes.data, 0)
        fn('glVertexArrayVertexBuffer', None, U, U, U, S, I)(self.array, 0, self.buffer, 0, 12)
        fn('glBindVertexArray', None, U)(self.array)
        fn('glViewport', None, I, I, I, I)(0, 0, W, H)
        fn('glBlendFuncSeparate', None, U, U, U, U)(0, 0x0303, 0, 0x0303)
        ENABLE(0x809d)
        assert not ERROR()

    def read(self, name, integer=False):
        # Read through an FBO so that Mesa D3D12 need not download a texture
        # directly while the same storage is still bound for image atomics.
        read_framebuffer = 0x8CA8
        previous = I()
        fn('glGetIntegerv', None, U, P)(0x8CAA, C.byref(previous))
        result = np.empty((H, W), 'u4') if integer else np.empty((H, W, 4), 'f4')
        fn('glFlush', None)()
        fn('glNamedFramebufferTexture', None, U, U, U, I)(self.reader, ATTACHMENT, name, 0)
        SWITCH(read_framebuffer, self.reader)
        fn('glReadPixels', None, I, I, I, I, U, U, P)(
            0, 0, W, H, RED_INT if integer else RGBA, UINT if integer else FLOAT, result.ctypes.data)
        SWITCH(read_framebuffer, previous.value)
        assert not ERROR() and np.isfinite(result).all()
        return result

    def layer(self, shader, alpha=.5, key=KEY, shift=0., joints=None, valid=True, z=0., dy=0.):
        use(shader)
        attr = lambda name: ATTR(shader, name.encode())
        loc = lambda name: LOC(shader, name.encode())
        position = attr('position')
        fn('glVertexArrayAttribFormat', None, U, U, I, U, C.c_ubyte, U)(self.array, position, 3, FLOAT, 0, 0)
        fn('glVertexArrayAttribBinding', None, U, U, U)(self.array, position, 0)
        fn('glEnableVertexArrayAttrib', None, U, U)(self.array, position)
        attrib = fn('glVertexAttrib4f', None, U, F, F, F, F)
        attrib(attr('diffuse_color'), 1, 1, 1, alpha)
        if attr('texture_index') >= 0:
            fn('glVertexAttribI1i', None, U, I)(attr('texture_index'), 0)
        BIND(0, self.white)
        BIND(7, self.extent[3])
        UNIFORM(loc('st_mode'), 1)
        UNIFORM(loc('stoch_masks'), 7)
        for name in ('tex0', 'tex1', 'diffuseMap', 'bumpMap', 'specularMap'):
            UNIFORM(loc(name), 0)
        matrix = fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)
        identity = np.eye(4, dtype='f4')
        mv = identity.copy()
        mv[3, 2] = z
        matrix(loc('modelview_matrix'), 1, 0, mv.ctypes.data)
        matrix(loc('projection_matrix'), 1, 0, identity.ctypes.data)
        matrix(loc('texture_matrix0'), 1, 0, identity.ctypes.data)
        if joints is not None:
            attrib(attr('weight4'), .5, 1.5, 0, 0)
            palette = np.stack([identity[:3], identity[:3]])
            upload = fn('glUniformMatrix3x4fv', None, I, I, C.c_ubyte, P)
            upload(loc('matrixPalette'), 2, 0, palette.ctypes.data)
            palette[:, 0, 3] = np.asarray(joints) * 2 / W
            upload(loc('motionPalette'), 2, 0, palette.ctypes.data)
        mv[3, 0] = shift * 2 / W
        mv[3, 1] = dy * 2 / H
        matrix(loc('motionModelView'), 1, 0, mv.ctypes.data)
        matrix(loc('motionProjection'), 1, 0, identity.ctypes.data)
        fn('glUniform1ui', None, I, U)(loc('motionKey'), key)
        fn('glUniform2f', None, I, F, F)(loc('motionSize'), W, H)
        UNIFORM(loc('motionValid'), (2 if joints is not None else 1) if valid else 0)
        DRAW(4, 0, 3)
        fn('glDisableVertexArrayAttrib', None, U, U)(self.array, position)
        assert not ERROR(), shader

    def emit(self, layers, depth=.75, partial=False, family='fullbright'):
        values = []
        for candidate in (False, True):
            for image in self.extent[:3]:
                CLEAR(image, 0, RED_INT, UINT, C.byref(U(MASK)))
            SWITCH(FRAMEBUFFER, self.main)
            ENABLE(DEPTH)
            DEPTH_WRITE(1)
            clear = fn('glClearBufferfv', None, U, I, P)
            clear(0x1801, 0, C.byref(F(depth)))
            if partial:
                use(self.one)
                fn('glDepthFunc', None, U)(0x0207)
                DRAW(4, 0, 3)
            clear(0x1800, 0, (F * 4)(1, 0, 0, 0))
            DEPTH_WRITE(0)
            fn('glDepthFunc', None, U)(0x0203)
            ENABLE(BLEND)
            ENABLE(0x8037)
            fn('glPolygonOffset', None, F, F)(-1/256, -1.)
            for args in layers:
                shader = self.programs[family, 'joints' in args][candidate]
                self.layer(shader, **args)
            fn('glMemoryBarrier', None, U)(0x20 | 0x100 | 0x400)
            DISABLE(0x8037)
            DISABLE(BLEND)
            DISABLE(DEPTH)
            SWITCH(FRAMEBUFFER, self.output)
            BIND(10, self.trans)
            use(self.lanes)
            DRAW(4, 0, 3)
            values.append(np.stack([self.read(tex) for tex in self.raw], axis=2).reshape(H, W, 8, 2))
        assert np.array_equal(*values) and np.all(values[0][:, :, :, 1] == 0.)
        return values[0][:, :, :, 0], *[self.read(tex, True) for tex in self.extent[:3]]

    def blend(self, prior=KEY, changes=(), available=True, winner=True, draw=True):
        current = [self.current, self.aux, self.history, self.extra, self.mask, self.depth, self.old_depth]
        for i, name in enumerate(('alpha_st_current', 'alpha_st_aux', 'alpha_st_history', 'alpha_st_extra',
                                  'alpha_st_mask', 'depthMap', 'sceneDepth')):
            BIND(i, current[i])
            use(self.resolve)
            UNIFORM(location(self.resolve, name), i)
        for name, value in ((self.current, (0,0,0,1)), (self.aux, (1,1,.5,.5 if winner else 0)),
                            (self.extra, (1,0,0,0)), (self.mask, (float(draw),0,0,0))):
            CLEAR(name, 0, RGBA, FLOAT, (F * 4)(*value))
        history = np.ones((H,W,4), 'f4')
        history[:, :, 0] = np.arange(W) / W
        history[:, :, 1] = np.arange(W) % 2
        upload = fn('glTextureSubImage2D', None, U, I, I, I, I, I, U, U, P)
        upload(self.history, 0, 0, 0, W, H, RGBA, FLOAT, history.ctypes.data)
        CLEAR(self.depth, 0, 0x1902, FLOAT, C.byref(F(.75)))
        fn('glCopyImageSubData', None, U,U,I,I,I,I,U,U,I,I,I,I,I,I,I)(
            self.depth, TEX, 0, 0, 0, 0, self.old_depth, TEX, 0, 0, 0, 0, W, H, 1)
        CLEAR(self.extent[3], 0, RED_INT, UINT, C.byref(U(prior)))
        for tex, x, data in changes:
            identity = tex in self.extent
            column = ((U if identity else F) * H)(*([data] * H))
            upload(tex, 0, x, 0, 1, H, RED_INT if identity else 0x1902,
                   UINT if identity else FLOAT, column)
        UNIFORM(location(self.resolve, 'stoch_history_valid'), 1)
        UNIFORM(location(self.resolve, 'motionHistory'), int(available))
        fn('glUniform1f', None, I, F)(location(self.resolve, 'stoch_weight'), .125)
        SWITCH(FRAMEBUFFER, self.temporal)
        DRAW(4, 0, 3)
        return self.read(self.blended), self.read(self.left)[:, :, 1]


def compare():
    t = Trial()
    center = np.s_[:, 3:-3]
    zero = 0x80008000
    pos = (32768-1024) << 16 | (32768+1024)
    for family in ('alpha', 'pbralpha', 'fullbright', 1, 5, 9, 13):
        for shift in (dict(shift=1.), dict(joints=(-1., 3.))):
            lanes, x, y, keys = t.emit([shift], family=family)
            assert np.all(lanes == .5) and np.all(keys == KEY), family
            assert np.all(x[center] == pos) and np.all(y[center] == zero), (family, shift, x[0, :4])
            assert np.all(x[:, -1] == 0)
    print('PASS 14 unchanged 8-lane RG16F draws, rigid and two-joint displacement')
    lanes, x, y, _ = t.emit([dict(shift=1.), dict(z=.75, shift=-1.)], partial=True)
    assert np.all(lanes[:, :, :7] == 1) and np.all(lanes[:, :, 7] == .5)
    assert np.all(x[center] == pos) and np.all(y[center] == zero)
    for layer in (dict(z=.75), dict(alpha=0.), dict(alpha=np.nan)):
        lanes, x, y, keys = t.emit([layer])
        assert np.all(lanes == 1.) and np.all(x == MASK) and np.all(y == MASK) and np.all(keys == MASK)
    for layer in (dict(shift=32.), dict(shift=np.nan), dict(valid=False), dict(key=0)):
        lanes, x, y, keys = t.emit([layer, {}])
        assert np.all(lanes == .25) and np.all(x == 0) and np.all(y == 0)
        assert np.all(t.blend()[1] == 1.)
    for layers in ([dict(shift=i/32.) for i in range(64)], [dict(shift=i/32.) for i in reversed(range(64))]):
        lanes, x, y, keys = t.emit(layers)
        assert np.all(lanes == 0.) and np.all(x[center] == ((32768-63*32) << 16 | 32768))
        assert np.all(t.blend()[1] == 1.)
    assert np.all(t.emit([{}, dict(key=0x200001)])[3] == 0)
    assert np.all(t.blend()[1] == 1.)
    print('PASS one open depth lane, occlusion, invalid opacity, range, pose, mixed owners and 64 layers')
    for shift in (0., .5, 1., -1.):
        layers = [dict(key=0x100000 | 1 << i, joints=(shift-1, shift+1)) for i in range(10)]
        lanes, x, y, keys = t.emit(layers)
        both = 0x1003ff
        assert np.all(keys == both)
        image, dropped = t.blend(both)
        assert np.all(dropped[center] == 0.)
        expected = np.arange(3, W-3) + shift
        assert np.allclose(image[:, 3:-3, 0], expected * .875 / W, atol=.0005)
        assert np.all(t.blend(both ^ 1)[1] == 1.)
        assert np.all(t.blend(both, available=False)[1] == 1.)
        assert np.all(t.blend(both, winner=False)[1] == 1.)
        assert np.all(t.blend(both, draw=False)[0] == 0.)
        for tex, data in ((t.old_depth, .5), (t.depth, .625), (t.extent[3], KEY)):
            image, dropped = t.blend(both, ((tex, 40, data),))
            assert np.all(dropped[:, 10:35] == 0.) and np.all(dropped[:, 45:105] == 0.)
            if tex == t.depth or (tex == t.old_depth and shift != .5):
                assert np.all(dropped[:, 40] == 1.)
            if shift == .5 and tex != t.depth:
                assert np.all(dropped[:, 38:42] == 1.) and np.all(image[:, 38:42, :3] == 0.)
    print('PASS ten-layer still, subpixel and signed motion, old/new D24, exit, Catmull-Rom taps, empty-depth veto')
    for dy in (0., .25, -.25):
        area = np.s_[3:-3, 39]
        t.emit([dict(shift=.5, dy=dy)])
        old = (t.extent[3], 40, KEY | 2)
        edge = (t.extent[2], 40, KEY | 2)
        # A previous layer that has left is rejected. Its current presence
        # across a fractional boundary allows reuse with matching motion.
        assert np.all(t.blend(changes=[old])[1][area] == 1.)
        assert np.all(t.blend(changes=[old, edge])[1][area] == 0.)
        assert np.all(t.blend(changes=[old, edge, (t.depth, 40, .25)])[1][area] == 1.)
        assert np.all(t.blend(changes=[old, edge, (t.extent[0], 40, 0)])[1][area] == 1.)
    print('PASS fractional edge witnesses along one and two axes, departures, new depth and stale motion')
    assert not ERROR()


if __name__ == '__main__':
    run(compare)
