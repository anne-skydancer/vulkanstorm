# SPDX-License-Identifier: GPL-3.0-or-later
"""M3 indexed scene. Run python scripts/tests/renderer_scene_gl.py on Windows GL 4.6.

The current path uses the viewer's Slang G-buffer and palette adapter. Compare
with analytical pixels and, when present locally, the Firestorm 7.2.5 programs.
Pass --require-oracle to fail a checkout without the pinned Git object.
Selection output, flat atmosphere, directional combine and the water overlay
are diagnostic controls. This fixture has no dependency on the lamp extension.
"""
import ctypes as C
from functools import lru_cache
from pathlib import Path
import subprocess
import sys

import numpy as np

from test_renderer_palette import ROOT as REPO, adapted_shader

REQUIRE = '--require-oracle' in sys.argv
if REQUIRE:
    sys.argv.remove('--require-oracle')
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'perf'))
from slang_gbuffer import (I, P, F, S, U, ROOT, RGBA, RGBA32F, FLOAT, VERTEX, FRAGMENT,
                           FRAMEBUFFER, ATTACHMENT, fn, program, use, bind_geometry,
                           location, texture, run)
from slang_copy import DEPTH, D32F, NEAREST

ORACLE = '4ac201fdc56127de27de34567286885f4e75d194'  # Firestorm_Release_7.2.5.81788
N = 128
IDENTITY = np.eye(4, dtype='f')
EYE = IDENTITY.copy()
EYE[2] = (0, 0, -2, -1)  # surface at eye z=-d writes depth d
SUN = EYE.copy()
SUN[0] = (1, 0, .5, .4375)  # at depth .875, the sun and camera coincide
LAYERS = ((.8, .36, .12, .375), (.26, .78, .9, .25))
WATER = (.02, .13, .23, .3)
WHITE = (1., 1., 1., 1.)
# Bottom-up display pixels, depth, colour and two joint indices. Joint zero
# is stationary. The blocker is absent from both camera lists.
WALL, BODY, TOOL, BLOCKER, FAR, NEAR, PLANE, LABEL = range(8)
QUADS = (
    (0, 0, N, N, .875, WHITE, 0, 0),
    (32, 32, 40, 64, .625, WHITE, 1, 2),
    (64, 56, 32, 16, .375, WHITE, 2, 2),
    (-16, 40, 16, 40, .125, WHITE, 0, 0),
    (8, 24, 96, 80, .75, LAYERS[0], 0, 0),
    (40, 16, 80, 88, .25, LAYERS[1], 0, 0),
    (0, 0, N, 64, 0, WATER, 0, 0),
    (4, 108, 48, 16, 0, WHITE, 0, 0),
)
HEADER = """#version 460 core
#define MAX_JOINTS_PER_MESH_OBJECT 110
#define HAS_EMISSIVE 1
#define GBUFFER_FLAG_HAS_PBR 0.67
#define GET_GBUFFER_FLAG(data, flag) (abs(data-flag)<0.1)
struct GBufferInfo { vec4 albedo; vec4 specular; vec3 normal; vec4 emissive;
                     float gbufferFlag; float envIntensity; };
"""
SCREEN = """out vec4 vary_fragcoord;
out vec3 trans_center;
void main() {
    vec2 p=vec2((gl_VertexID << 1)&2,gl_VertexID&2);
    gl_Position=vec4(2*p-1,0,1);
    vary_fragcoord=gl_Position;
    trans_center=vec3(.25,.125,.125);
}
"""
COMBINE = """uniform sampler2D diffuseMap, depthMap, lampMap, shadowMap;
out vec4 result;
void main() {
    ivec2 q=ivec2(gl_FragCoord.xy);
    float z=texelFetch(depthMap,q,0).x;
    vec2 sun=gl_FragCoord.xy+vec2(32*(.875-z),0);
    float blocker=texelFetch(shadowMap,ivec2(4*sun),0).x;
    float direct=blocker+.001 < z ? 0.0 : .65;
    result=vec4(.8*((.2+direct)*texelFetch(diffuseMap,q,0).rgb+texelFetch(lampMap,q,0).rgb),1);
}
"""
PICK = """in vec2 vary_texcoord0;
uniform sampler2D diffuseMap;
uniform float part;
out vec4 result;
void main() {
    if (texture(diffuseMap,vary_texcoord0).a < .5) discard;
    result=vec4(part,vary_texcoord0,gl_FragCoord.z);
}
"""
AIR = """void calcAtmosphericVars(vec3 p,vec3 l,float b,out vec3 s,out vec3 a,out vec3 d,out vec3 t)
{ s=a=d=vec3(0); t=vec3(1); }
vec4 applySkyAndWaterFog(vec3 p,vec3 d,vec3 t,vec4 c) { return c; }
"""


def programs(reference):
    @lru_cache(None)
    def source(name):
        path = ROOT / (name + '.glsl')
        if reference:
            relative = path.resolve().relative_to(REPO).as_posix()
            return subprocess.check_output(['git', 'show', ORACLE + ':' + relative], cwd=REPO).decode()
        return path.read_text(encoding='utf-8-sig')

    def link(vertices, fragments, defines='', generated=False):
        passes = [(VERTEX, HEADER + defines + v) for v in vertices]
        passes.extend((FRAGMENT, ('' if generated else HEADER + defines) + f) for f in fragments)
        return program(passes)

    skin = source('avatar/objectSkinV') if reference else adapted_shader()
    rig = '#define HAS_SKIN 1\n'
    uv = source('deferred/textureUtilV')
    global_f = source('deferred/globalF')
    srgb = source('environment/srgbF')
    utility, marker, tail = source('deferred/deferredUtil').partition('vec3 pbrBaseLight(')
    assert marker and 'uniform vec4 waterPlane;' in tail
    water_clip = tail[tail.index('uniform vec4 waterPlane;'):]
    vertex = 'void passTextureIndex() {}\n'
    material = [source('deferred/pbropaqueF'), global_f, srgb] if reference else [source('slang/gbuffer/pbr4')]
    return {
        'geometry': link([source('deferred/pbropaqueV'), skin, uv], material, rig, not reference),
        'sun': link([source('deferred/pbrShadowAlphaMaskV'), skin, uv, vertex],
                    [source('deferred/pbrShadowAlphaMaskF')], rig),
        'pick': link([source('interface/highlightV'), skin], [PICK], rig),
        'lamp': link([SCREEN], [source('../class3/deferred/pointLightF'), global_f, srgb, utility,
                                source('deferred/gbufferUtil')]),
        'combine': link([SCREEN], [COMBINE]),
        'glass': link([source('deferred/fullbrightV'), vertex + 'void calcAtmospherics(vec3 v) {}'],
                      [source('deferred/fullbrightF'), global_f, srgb, water_clip, AIR], '#define IS_ALPHA 1\n'),
        'hud': link([source('interface/uiV')], [source('interface/uiF')]),
    }


def indexed_quads():
    vertices = []
    for x, y, w, h, z, tint, a, b in QUADS:
        for u, v in ((0, 0), (1, 0), (1, 1), (0, 1)):
            vertices.append([2*(x+u*w)/N-1, 2*(y+v*h)/N-1, -z, *tint, 0, 0, 1, 1, 0, 0, 1,
                             u, v, 0, 0, 0, 0, a+.5, b+.5, 0, 0])
    data = np.array(vertices, 'f')
    indices = np.array([0, 1, 2, 0, 2, 3], np.uint16)
    vao, vbo, ibo = U(), U(), U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    for name, array in ((vbo, data), (ibo, indices)):
        fn('glCreateBuffers', None, I, P)(1, C.byref(name))
        fn('glNamedBufferStorage', None, U, S, P, U)(name, array.nbytes, array.ctypes.data, 0)
    fn('glVertexArrayVertexBuffer', None, U, U, U, S, I)(vao, 0, vbo, 0, data.strides[0])
    fn('glVertexArrayElementBuffer', None, U, U)(vao, ibo)
    return vao


def image(values):
    data = np.ascontiguousarray(values, dtype='f').reshape(-1, 1, 4) if np.ndim(values) == 1 else values
    tex = texture(RGBA32F, data.shape[:2][::-1], pixels=data.ctypes.data)
    for key in (0x2800, 0x2801):
        fn('glTextureParameteri', None, U, U, I)(tex, key, NEAREST)
    return tex


def materials():
    y, x = np.indices((8, 8))
    wall = np.ones((8, 8, 4), 'f')
    wall[..., :3] = np.where(((x+y) % 2)[..., None], [.32, .55, .4], [.22, .39, .59])
    mask = np.full((8, 8, 4), [.75, .43, .23, 1], 'f')
    mask[..., 3] = np.choose((x+3*y) % 4, [0., .5-1/1024, .5, 1.])
    # A red border catches broken scissoring on any of the four sides.
    label = np.full((8, 24, 4), [.95, .04, .03, 1], 'f')
    label[1:-1, 1:-1] = (.15, .16, .17, .875)
    for i, row in enumerate(('100010111', '110110001', '101010111', '100010001', '100010111')):
        for j, bit in enumerate(row):
            if bit == '1':
                label[6-i, 3+2*j:5+2*j] = WHITE
    return [wall, mask, np.full((1, 1, 4), [.18, .8, .72, 1], 'f'), label]


class Target:
    def __init__(self, count=1, side=N):
        self.size = (side, side)
        self.fbo = U()
        fn('glCreateFramebuffers', None, I, P)(1, C.byref(self.fbo))
        slots = (U*count)(*range(ATTACHMENT, ATTACHMENT+count))
        self.colour = [texture(RGBA32F, self.size) for _ in slots]
        self.depth = texture(D32F, self.size)
        for key, tex in zip((*slots, 0x8D00), [*self.colour, self.depth]):
            fn('glNamedFramebufferTexture', None, U, U, U, I)(self.fbo, key, tex, 0)
            for param in (0x2800, 0x2801):
                fn('glTextureParameteri', None, U, U, I)(tex, param, NEAREST)
        fn('glNamedFramebufferDrawBuffers', None, U, I, P)(self.fbo, count, slots)
        assert fn('glCheckNamedFramebufferStatus', U, U, U)(self.fbo, FRAMEBUFFER) == 0x8CD5

    def bind(self):
        fn('glBindFramebuffer', None, U, U)(FRAMEBUFFER, self.fbo)
        fn('glViewport', None, I, I, I, I)(0, 0, *self.size)
        fn('glClear', None, U)(0x4100)

    def read(self, index=0):
        depth = index == 'z'
        pixels = np.empty(self.size[::-1] + (() if depth else (4,)), 'f')
        tex = self.depth if depth else self.colour[index]
        fn('glGetTextureImage', None, U, I, U, U, I, P)(tex, 0, DEPTH if depth else RGBA, FLOAT,
                                                       pixels.nbytes, pixels.ctypes.data)
        assert np.isfinite(pixels).all() and not fn('glGetError', U)()
        return pixels


class Scene:
    def __init__(self, sources):
        self.vao = indexed_quads()
        self.wall, self.mask, self.tool, self.label = map(image, sources)
        self.white = image(WHITE)
        self.bump = image((.5, .5, 1, 1))
        self.orm = image((1, .75, .125, 1))
        self.gbuffer = Target(4)
        self.sun, self.pick = Target(side=4*N), Target()
        self.lamp, self.screen = Target(), Target()
        self.palette = U()
        fn('glCreateBuffers', None, I, P)(1, C.byref(self.palette))
        fn('glNamedBufferStorage', None, U, S, P, U)(self.palette, 12*48, None, 0x100)
        fn('glBindBufferBase', None, U, U, U)(0x90D2, 7, self.palette)

    def frame(self, shaders, reference, frame, step, worn, blocker, reverse):
        def select(name):
            nonlocal shader
            shader = shaders[name]
            use(shader)
            bind_geometry(shader, self.vao)

        def loc(name):
            return location(shader, name)

        def sampler(slot, name, tex):
            fn('glUniform1i', None, I, I)(loc(name), slot)
            unit(slot, tex)

        def mat(name, value):
            # The pinned static alpha stage consumes the combined matrix.
            slot = fn('glGetUniformLocation', I, U, C.c_char_p)(shader, name.encode())
            if slot >= 0:
                data = np.ascontiguousarray(value.T, dtype='f')
                fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)(slot, 1, 0, data.ctypes.data)

        def draw(part, tex):
            unit(0, tex)
            fn('glDrawElementsBaseVertex', None, U, I, U, P, I)(4, 6, 0x1403, None, 4*part)

        shader = 0
        enable, disable = (fn('gl'+name, None, U) for name in ('Enable', 'Disable'))
        scalar = fn('glUniform1f', None, I, F)
        unit = fn('glBindTextureUnit', None, U, U)
        fullscreen = fn('glDrawArrays', None, U, I, I)
        write = fn('glDepthMask', None, C.c_ubyte)
        depth, blend, clip = 0xB71, 0xBE2, 0xC11
        out = {}
        pose = np.tile(IDENTITY[:3], (3, 1, 1))
        pose[1:, 0, 3] = 2*step*8/N
        pose[2, 1, 3] = 2*step*32/N
        slot = 1+4*(frame % 3)
        if not reference:
            fn('glNamedBufferSubData', None, U, S, S, P)(self.palette, slot*48, pose.nbytes, pose.ctypes.data)
        camera = [(WALL, self.wall), (BODY, self.mask)] + ([(TOOL, self.tool)] if worn else [])
        enable(depth)
        for name, target in [('geometry', self.gbuffer), ('sun', self.sun), ('pick', self.pick)]:
            select(name)
            target.bind()
            mat('texture_matrix0', IDENTITY)
            mat('modelview_matrix', IDENTITY)
            mat('projection_matrix', SUN if name == 'sun' else EYE)
            if reference:
                fn('glUniformMatrix3x4fv', None, I, I, C.c_ubyte, P)(loc('matrixPalette'), 3, 0, pose.ctypes.data)
            else:
                fn('glUniform1i', None, I, I)(loc('displayPose'), (slot << 8) | 3)
            sampler(0, 'diffuseMap', self.white)
            if name != 'pick':
                scalar(loc('minimum_alpha'), .5)
                for kind in (['base_color', 'normal', 'metallic_roughness', 'emissive']
                             if name == 'geometry' else ['base_color']):
                    fn('glUniform4fv', None, I, I, P)(loc('texture_'+kind+'_transform'), 2,
                                                     (F*8)(1, 1, 0, 0, 0, 0, 0, 0))
            if name == 'geometry':
                sampler(1, 'bumpMap', self.bump)
                sampler(2, 'specularMap', self.orm)
                sampler(3, 'emissiveMap', self.white)
                scalar(loc('metallicFactor'), 1)
                scalar(loc('roughnessFactor'), 1)
            for part, tex in camera:
                if name == 'pick':
                    scalar(loc('part'), part+1)
                draw(part, tex)
            if name == 'sun' and blocker:
                draw(BLOCKER, self.white)
            out[name+'_z'] = target.read('z')
        out['pick'] = self.pick.read()
        out['base'] = self.gbuffer.read()
        disable(depth)
        self.lamp.bind()
        select('lamp')
        mat('inv_proj', np.linalg.inv(EYE))
        for i, name in enumerate(('diffuseRect', 'specularRect', 'normalMap')):
            sampler(i, name, self.gbuffer.colour[i])
        sampler(3, 'depthMap', self.gbuffer.depth)
        sampler(4, 'lightFunc', self.white)
        scalar(loc('falloff'), .125)
        scalar(loc('size'), 1.5)
        fn('glUniform3f', None, I, F, F, F)(loc('color'), .4, .25, .6)
        fullscreen(4, 0, 3)
        out['lamp'] = self.lamp.read()

        self.screen.bind()
        select('combine')
        sampler(0, 'diffuseMap', self.gbuffer.colour[0])
        sampler(1, 'depthMap', self.gbuffer.depth)
        sampler(2, 'lampMap', self.lamp.colour[0])
        sampler(3, 'shadowMap', self.sun.depth)
        fullscreen(4, 0, 3)
        out['lit'] = self.screen.read()
        # Both sorted lists depth-test against the same opaque publication.
        attach = fn('glNamedFramebufferTexture', None, U, U, U, I)
        attach(self.screen.fbo, 0x8D00, self.gbuffer.depth, 0)
        write(0)
        enable(blend)
        fn('glBlendFunc', None, U, U)(0x302, 0x303)
        for sign, part in ((-1, PLANE), (1, LABEL)):
            enable(depth)
            select('glass')
            mat('modelview_matrix', IDENTITY)
            mat('projection_matrix', EYE)
            mat('modelview_projection_matrix', EYE)
            mat('texture_matrix0', IDENTITY)
            scalar(loc('waterSign'), sign)
            fn('glUniform4f', None, I, F, F, F, F)(loc('waterPlane'), 0, 1, 0, 0)
            for pane in ((NEAR, FAR) if reverse else (FAR, NEAR)):
                draw(pane, self.white)
            out['pre' if sign < 0 else 'post'] = self.screen.read()
            disable(depth)
            select('hud')
            mat('modelview_projection_matrix', EYE)
            mat('texture_matrix0', IDENTITY)
            if part == LABEL:
                enable(clip)
                fn('glScissor', None, I, I, I, I)(6, 110, 44, 12)
            draw(part, self.label if part == LABEL else self.white)
            disable(clip)
        out['final'] = self.screen.read()
        assert np.array_equal(out['geometry_z'], self.gbuffer.read('z'))
        disable(blend)
        write(1)
        attach(self.screen.fbo, 0x8D00, self.screen.depth, 0)
        return out


def linear(rgb):
    a = np.asarray(rgb, dtype=np.float64)
    return np.where(a <= .04045, a/12.92, ((a+.055)/1.055)**2.4)


def point(base, depth, x, y):
    """Direct point response for a flat +Z surface, evaluated at pixel centres."""
    def norm(a):
        return np.linalg.norm(a, axis=2, keepdims=True)

    p = np.stack((2*x/N-1, 2*y/N-1, -depth), axis=2)
    incident = [.25, .125, .125] - p
    distance = norm(incident)
    light, view = incident/distance, -p/norm(p)
    half = (light+view)/norm(light+view)
    nl, nv, nh = (a[..., 2:] for a in (light, view, half))
    f0 = .04*.875 + base*.125
    grazing = np.minimum(1, 25*f0.max(axis=2, keepdims=True))
    fresnel = f0 + (grazing-f0)*(1-np.sum(view*half, axis=2, keepdims=True))**5
    r = .75**4
    smith = (nl+np.sqrt(r+(1-r)*nl**2)) * (nv+np.sqrt(r+(1-r)*nv**2))
    specular = fresnel*r/(smith*(1+(r-1)*nh**2)**2)
    diffuse = (1-fresnel)*base*.96*.875
    attenuation = 2*np.maximum(0, (1-distance/1.5)/1.125)**2
    return [.4, .25, .6]*attenuation*3.25*nl*(diffuse+specular)/np.pi


def expected(sources, step, worn, blocker, reverse):
    """Independent rectangle coverage, nearest cutout, receiver and blend order."""
    y, x = np.indices((N, N))+.5
    pick = np.zeros((N, N, 4))
    base = np.zeros((N, N, 3))
    sun = np.ones((4*N, 4*N))
    for part in (WALL, BODY, TOOL, BLOCKER):
        if (part == TOOL and not worn) or (part == BLOCKER and not blocker):
            continue
        left, bottom, w, h, z = QUADS[part][:5]
        if part in (BODY, TOOL):
            left += step*8
            bottom += step*(16 if part == BODY else 32)
        patch = sources[part] if part != BLOCKER else np.ones((1, 1, 4))
        texels = patch.repeat(h//patch.shape[0], axis=0).repeat(w//patch.shape[1], axis=1)
        keep = texels[..., 3] >= .5
        sx = left+int((.875-z)*32)
        sun[4*bottom:4*(bottom+h), 4*sx:4*(sx+w)][keep.repeat(4, 0).repeat(4, 1)] = z
        if part == BLOCKER:
            continue
        region = np.s_[bottom:bottom+h, left:left+w]
        base[region][keep] = linear(texels[keep, :3])
        pick[region][keep] = np.column_stack((np.full(keep.sum(), part+1),
                                              (x[region][keep]-left)/w, (y[region][keep]-bottom)/h,
                                              np.full(keep.sum(), z)))
    depth = pick[..., 3]
    lamp = point(base, depth, x, y)
    blocked = sun[(4*y).astype(int), (4*(x+(.875-depth)*32)).astype(int)] < depth
    colour = .8*(lamp+base*np.where(blocked[..., None], .2, .85))
    taps = dict(geometry_z=depth, pick_z=depth, pick=pick, sun_z=sun,
                base=base, lamp=lamp, lit=colour.copy())
    for below in (True, False):
        for pane in ((NEAR, FAR) if reverse else (FAR, NEAR)):
            left, bottom, w, h, z, rgba = QUADS[pane][:6]
            cover = (x > left) & (x < left+w) & (y > bottom) & (y < bottom+h) & (depth > z) & ((y < 64) == below)
            colour[cover] = (1-rgba[3])*colour[cover] + rgba[3]*linear(rgba[:3])
        taps['pre' if below else 'post'] = colour.copy()
        if below:
            colour[:64] = (1-WATER[3])*colour[:64] + WATER[3]*np.array(WATER[:3])
    label = sources[3][1:-1, 1:-1].repeat(2, 0).repeat(2, 1)
    region = colour[110:122, 6:50]
    region[:] = label[..., :3]*label[..., 3:] + region*(1-label[..., 3:])
    taps['final'] = colour
    return taps


def verify():
    available = subprocess.run(['git', 'cat-file', '-e', ORACLE+'^{commit}'], cwd=REPO,
                               stderr=subprocess.DEVNULL).returncode == 0
    if not available:
        assert not REQUIRE, 'Firestorm 7.2.5.81788 Git object required'
        print('SKIP Firestorm comparison, missing local Git object', ORACLE)
    inputs = materials()
    scene = Scene(inputs)
    live = programs(False)
    oracle = programs(True) if available else None
    cases = [(-1, True, True, False), (0, True, True, False), (1, True, True, False),
             (0, False, True, False), (0, True, False, False), (0, True, True, True)]
    cases.append(cases[0])
    peak_cpu = peak_oracle = 0.
    frames = []
    for frame, case in enumerate(cases):
        actual = scene.frame(live, False, frame, *case)
        frames.append(actual)
        analytical = expected(inputs, *case)
        pinned = scene.frame(oracle, True, frame, *case) if available else None
        for name, pixels in actual.items():
            if pinned:
                np.testing.assert_allclose(pixels, pinned[name], atol=3e-6, rtol=0, err_msg=f'7.2.5 {frame} {name}')
                peak_oracle = max(peak_oracle, float(np.max(np.abs(pixels-pinned[name]))))
            if analytical[name].shape != pixels.shape:
                pixels = pixels[..., :3]
            np.testing.assert_allclose(pixels, analytical[name], atol=3e-6, rtol=0, err_msg=f'CPU {frame} {name}')
            peak_cpu = max(peak_cpu, float(np.max(np.abs(pixels-analytical[name]))))
    for key in frames[0]:
        np.testing.assert_array_equal(frames[0][key], frames[-1][key])
    below, across, above, detached, no_blocker, reversed_glass = frames[:6]
    for frame, expected_counts in ((below, (512, 0)), (across, (256, 256)), (above, (0, 512)), (detached, (0, 0))):
        assert tuple(np.count_nonzero(a == 3) for a in np.split(frame['pick'][..., 0], 2)) == expected_counts
    np.testing.assert_array_equal(across['lamp'], no_blocker['lamp'])
    assert np.count_nonzero(across['lit'] != no_blocker['lit']) == 16*40*3
    assert np.any(across['pre'] != reversed_glass['pre']) and np.any(across['post'] != reversed_glass['post'])
    print(f'PASS M3 {len(cases)} frames, {len(across)} taps per frame, {len(cases)*N*N:,} display samples, '
          f'{len(cases)*16*N*N:,} directional depth samples, CPU peak {peak_cpu:.3g}')
    if available:
        print(f'PASS Firestorm 7.2.5 shader subjects {ORACLE}, peak {peak_oracle:.3g}')


if __name__ == '__main__':
    run(verify)
