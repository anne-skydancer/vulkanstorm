# SPDX-License-Identifier: GPL-3.0-or-later
"""Isolate cone falloff, shadow resolution and a cube seam on the actual GL filter.

Run on Windows from the M1 checkout. No viewer or private capture is required.
The analytic half-plane and the three square light families are the test inputs.
"""
import ctypes as C
import json
import math
from pathlib import Path
import runpy
import subprocess

import numpy as np

from avatar_test import REPO, VIEW, fixture

ORACLE = 'Firestorm_Release_7.2.5.81788'
SHADERS = VIEW/'app_settings/shaders/class1/deferred'
# A 5 cm square projector, 2.5 cm deep, focus 0, radius 9. The wall is at -4 m.
FOV = 1.65
T = math.tan(.5*FOV)
DIST = .025/T
FAR = DIST + 13.5
SLOPE = .31
OFFSETS_MM = range(-15, 18, 4)
SIDE = 1024
W, H = 1024, 512
STEP = .001
GUARD = 16


def coverage():
    """Square beam on the +X face, front along -Z. |Y/X|<=1, 1/t <= -Z/X <= 1."""
    result = []
    for count, fov in [(4, .92), (8, FOV), (8, 3.)]:
        t = math.tan(.5*fov)
        # Integrate coverage on texel centres, independently of the continuous area.
        centres = -1 + (np.arange(4096)+.5)*2/4096
        fraction = max(0., (1.-1./t)/2.)
        assert abs(np.mean(centres*t >= 1.) - fraction) <= 1./4096
        result.append(dict(count=count, fov=fov, t=round(t, 6), side_fraction=round(fraction, 6),
                           faces=count*(5 if t>1.05 else 1), trial=count*(5 if t>1.10 else 1)))
    return result


def sources(height=H):
    vert, base = fixture()
    util = (SHADERS/'shadowStochasticUtil.glsl').read_text(encoding='utf-8')
    path = (SHADERS/'deferredUtil.glsl').relative_to(REPO).as_posix()
    oracle = subprocess.check_output(['git', 'show', ORACLE+':'+path], cwd=REPO).decode().replace('\r\n','\n')
    local = (REPO/path).read_text(encoding='utf-8')

    def body(text, name):
        start = text.index(name+'(')
        return text[start:text.index('\n}', start)+2]

    helpers = []
    for name in ['bool clipProjectedLightVars', 'vec4 getTexture2DLodDiffuse', 'vec3 getProjectedLightDiffuseColor']:
        src = body(oracle, name)
        if src != body(local, name):
            raise ValueError(f'Projection helper differs from {ORACLE} in {name}')
        helpers.append(src)
    # The reference helpers sample a white RGBA cookie. White is unchanged by sRGB decoding.
    # No contact occluder, normal offset, material response, transmission or tone mapping.
    frag = base[:base.index('uniform float range_m;')] + """
const float spot_shadow_reach = 128.;
const float size = 13.5;
const vec3 proj_n = vec3(0,0,-1), color = vec3(1);
const float proj_range = 13.475, proj_lod = 8., proj_focus = 0.;
uniform mat4 proj_mat;
layout(binding=1) uniform sampler2D projectionMap;
vec3 srgb_to_linear(vec3 c) { return c; }
""" + '\n'.join(helpers+[body(util, 'vec2 stSpotGradient'), body(util, 'vec3 sampleProjectorShadowRGB')]) + """
layout(location=0) out vec4 result;
float shadow(vec3 p) {
    return sampleProjectorShadowRGB(p, vec3(0.,0.,1.), vec2(.5)).x;
}
void main() {
    vec2 d = (gl_FragCoord.xy - 0.5*vec2(WIDTH,HEIGHT))*PITCH;
    vec3 p = vec3(4.+d.x, d.y, -4.);
    float dist, axial;
    vec3 lv;
    vec4 tc;
    float beam = 0.;
    if (!clipProjectedLightVars(vec3(0,0,CENTER_Z), p, dist, axial, lv, tc)
        && all(greaterThan(tc.xy,vec2(0))) && all(lessThan(tc.xy,vec2(1))))
        beam = getProjectedLightDiffuseColor(axial, tc.xy).r;
    // Identical screen pixel for both probes so Vogel rotation is held constant.
    result = vec4(shadow(p), shadow(vec3(3.99999,d.y,-4.)), shadow(vec3(4.00001,d.y,-4.)), beam);
}
"""
    return vert, (frag.replace('WIDTH', str(W)).replace('HEIGHT', str(height))
                  .replace('PITCH', str(STEP)).replace('CENTER_Z', str(.0125-DIST)))


def projection(near, far):
    # OpenGL perspective followed by NDC -> [0,1]. Column-major for glUniformMatrix4fv.
    c = far/(far-near)
    return np.array([[.5/T,0,0,0], [0,.5/T,0,0], [-.5,-.5,-c,-1], [0,0,-near*c,0]], np.float32)


def blockers(n, side, planar, near, offset):
    # Trace the same world half-plane from the lamp into each *guarded* view.
    # On the right face the ray is (1,v,u). Its distance along +X to z=-2 is -2/u.
    uv = (2*np.arange(n)+1-n) * (T/n if planar else 1/(n-2*GUARD))
    u, v = uv[None,:], uv[:,None]
    depth = np.where(u<0, -2./u, FAR) if side else 2.
    x = depth if side else 2.*u
    hit = (depth<FAR) & (v*depth < SLOPE*(x-2.) + .5*offset)
    return np.where(hit, FAR*(depth-near)/(depth*(FAR-near)), 1.)


def run(study=None, height=H):
    """Optional seam studies receive the same GL renderer and its reusable readback."""
    ctx = runpy.run_path(str(REPO/'scripts/perf/gl_test_context.py'))
    fn, u, i, p, f = ctx['fn'], C.c_uint, C.c_int, C.c_void_p, C.c_float
    vert, frag = sources(height)
    prog = ctx['program']([(0x8B31,vert), (0x8B30,frag)])
    ctx['use'](prog)
    location = fn('glGetUniformLocation', i, u, C.c_char_p)

    def loc(name):
        index = location(prog, name.encode())
        assert index >= 0, name
        return index

    def matrix(name, data):
        fn('glUniformMatrix4fv', None, i, i, C.c_ubyte, p)(loc(name), 1, 0, data.ctypes.data)

    uniform4 = fn('glUniform4f', None, i, f, f, f, f)
    upload = fn('glTextureSubImage2D', None, u,i,i,i,i,i,u,u,p)
    textures = (u*3)()
    fn('glCreateTextures', None, u,i,p)(0x0DE1, 3, textures)
    atlas, target, cookie = textures
    storage = fn('glTextureStorage2D', None, u,i,u,i,i)
    storage(atlas, 1, 0x8CAC, 2*SIDE, 2*SIDE)  # D32F
    storage(target, 1, 0x8814, W, height)  # RGBA32F
    storage(cookie, 9, 0x8058, 256, 256)
    white = np.ones(4, np.float32)
    for level in range(9):
        fn('glClearTexImage', None, u,i,u,u,p)(cookie, level, 0x1908, 0x1406, white.ctypes.data)
    for param, value in [(0x2800,0x2600), (0x2801,0x2600), (0x2802,0x812F), (0x2803,0x812F)]:
        fn('glTextureParameteri', None, u,u,i)(atlas, param, value)
    fn('glBindTextureUnit', None, u,u)(0,atlas)
    fn('glBindTextureUnit', None, u,u)(1,cookie)
    fb, vao = u(), u()
    fn('glCreateFramebuffers', None, i,p)(1,C.byref(fb))
    fn('glNamedFramebufferTexture', None, u,u,u,i)(fb,0x8CE0,target,0)
    assert fn('glCheckNamedFramebufferStatus', u,u,u)(fb,0x8D40) == 0x8CD5
    fn('glBindFramebuffer', None, u,u)(0x8D40,fb)
    fn('glCreateVertexArrays', None, i,p)(1,C.byref(vao))
    fn('glBindVertexArray', None, u)(vao)
    fn('glViewport', None, i,i,i,i)(0,0,W,height)
    fn('glUniform2f', None, i,f,f)(loc('proj_shadow_light_size'), .0023, .0023)
    matrix('proj_mat', projection(DIST,FAR-.025))
    identity = np.eye(4,dtype=np.float32)
    data = np.empty((height,W,4),np.float32)
    z = np.ones((2*SIDE,2*SIDE),np.float32)
    axis = (np.arange(W) + .5 - W/2)*STEP
    # Pixel footprint inside the shared diffuse helper. The colour and alpha
    # are both multiplied by the edge factor before premultiplication.
    uv = .5+(4.+axis)/(8.*T)
    edge = .25*min(1.,2.*(4.+.0125-DIST)/13.475)
    expected = np.clip((1.-uv)/edge,0.,1.)**2
    errors = []

    def render(mode, n, k, offset=0.):
        planar = mode=='planar'
        near = DIST+.01 if planar else max(DIST+.01,.05)
        matrix('proj_shadow_matrix', projection(near,FAR) if planar else identity)
        uniform4(loc('proj_shadow_grid'), *([1,1,0,0] if planar else [-1,near,FAR,GUARD]))
        uniform4(loc('proj_shadow_tile'), 0,0,n,1./(2*SIDE))
        z.fill(0. if mode=='solid' else 1.)
        for face, size in enumerate((n,k)):
            x = SIDE*face
            uniform4(loc(f'proj_shadow_cells[{face}]'),x,0,size,max(0,size-2*GUARD))
            if size and mode in ('cube','planar'):
                z[:size,x:x+size] = blockers(size, face, planar, near, offset)
        upload(atlas,0,0,0,2*SIDE,2*SIDE,0x1902,0x1406,z.ctypes.data)
        fn('glDrawArrays', None, u,i,i)(4,0,3)
        fn('glGetTextureImage', None, u,i,u,u,i,p)(target,0,0x1908,0x1406,data.nbytes,data.ctypes.data)
        assert np.isfinite(data).all() and ctx['gl'].glGetError()==0
        cone_error = float(np.max(np.abs(data[:,:,3]-expected)))
        assert cone_error < 1e-5, cone_error
        errors.append(cone_error)
        if mode in ('empty','solid'):
            if study is not None and mode=='solid' and min(n,k)==0:
                return data  # The study checks the missing-face fallback.
            assert np.max(np.abs(data[:,:,:3]-float(mode=='empty'))) < 1e-5
            return data if study is not None else None
        visibility = data[:,:,0]
        inside = abs(axis)<.25
        assert visibility[0,inside].max()<1e-5 and visibility[-1,inside].min()>.999, (mode,n,k)
        # Integrate coverage along Y to estimate the edge. Restrict results to
        # a lit swath within the cone, +-25 cm across the dominant-face seam.
        centre = STEP*(np.sum(1.-visibility,axis=0,dtype=np.float64) - height/2)
        dx = (centre-(SLOPE*axis+offset))[inside]*1000.
        if study is not None:
            return dx,data
        jump = np.abs(data[:,:,1]-data[:,:,2])
        return dx, float(jump.max())

    render('empty',1024,256)
    render('solid',1024,256)
    if study is not None:
        return study(render,ctx,errors)
    rows = []
    for mode,n,k in [('cube',256,256), ('cube',512,256), ('cube',1024,256), ('cube',1024,512),
                     ('cube',1024,1024), ('planar',256,0), ('planar',1024,0)]:
        results = [render(mode,n,k,mm*.001) for mm in OFFSETS_MM]
        dx = np.stack([r[0] for r in results])
        jumps = [r[1] for r in results]
        rows.append(dict(mode=mode, front=n, side=k, rms_mm=round(float(np.sqrt(np.mean(dx*dx))),4),
                         max_mm=round(float(np.max(abs(dx))),4), seam_at_9mm=round(jumps[OFFSETS_MM.index(9)],6),
                         median_jump=round(float(np.median(jumps)),6), worst_jump=round(max(jumps),6)))
    print(json.dumps(dict(coverage=coverage(), offsets_mm=list(OFFSETS_MM), falloff_max_error=max(errors),
                          shadow=rows), indent=2))
    assert rows[-1]['rms_mm'] < rows[-2]['rms_mm'] and rows[-1]['worst_jump'] < .01
    assert rows[4]['rms_mm'] < rows[0]['rms_mm'] and rows[4]['median_jump'] < rows[3]['median_jump']
    print('PASS. Empty and opaque controls, shared white projection, analytic edge, GL clean.')


if __name__ == '__main__':
    run()
