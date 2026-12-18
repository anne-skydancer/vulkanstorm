# SPDX-License-Identifier: GPL-3.0-or-later
"""Black-box GL comparison for an opaque edge in front of a transmitting sheet.

This adapter renders the viewer's alpha fragments and measures the existing
filter. Nothing here is an input to the independent renderer.
"""
import ctypes as C
from functools import partial
import json
import math
import runpy

import numpy as np

from avatar_test import REPO, VIEW, fixture


def caster_passes(ctx, depth, colour):
    """Render the static tile with the viewer's classic and PBR alpha programs.

    One texel of white diffuse input, constant colour per plane, no skinning.
    The half-plane is an early opaque depth writer unless marked as a blend
    core. Only the latter also draws in the transmission pass.
    """
    fn, u, i, p, f, b = ctx['fn'], C.c_uint, C.c_int, C.c_void_p, C.c_float, C.c_ubyte
    enable = fn('glEnable',None,u)
    disable = fn('glDisable',None,u)
    mask = fn('glColorMask',None,b,b,b,b)
    depth_mask = fn('glDepthMask',None,b)
    depth_func = fn('glDepthFunc',None,u)
    viewport = fn('glViewport',None,i,i,i,i)
    draw = fn('glDrawArrays',None,u,i,i)
    uniform = fn('glUniform1f',None,i,f)
    location = fn('glGetUniformLocation',i,u,C.c_char_p)
    bind = fn('glBindFramebuffer',None,u,u)
    fb,white = u(),u()
    fn('glCreateFramebuffers',None,i,p)(1,C.byref(fb))
    attach = fn('glNamedFramebufferTexture',None,u,u,u,i)
    attach(fb,0x8D00,depth,0)
    attach(fb,0x8CE0,colour,0)
    assert fn('glCheckNamedFramebufferStatus',u,u,u)(fb,0x8D40) == 0x8CD5
    fn('glCreateTextures',None,u,i,p)(0x0DE1,1,C.byref(white))
    fn('glTextureStorage2D',None,u,i,u,i,i)(white,1,0x8058,1,1)
    fn('glClearTexImage',None,u,i,u,u,p)(white,0,0x1908,0x1406,(f*4)(1,1,1,1))
    fn('glBindTextureUnit',None,u,u)(2,white)

    vert = """#version 460 core
uniform float ndcZ, alpha, albedo;
out vec4 post_pos, vertex_color;
out vec2 vary_texcoord0;
out float target_pos_x;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    post_pos = gl_Position = vec4(p*2.-1.,ndcZ,1.);
    target_pos_x = 0.;
    vertex_color = vec4(vec3(albedo),alpha);
    vary_texcoord0 = vec2(.5);
}
"""
    common = "#version 460 core\n#define STOCHASTIC_SHADOW_ALPHA 1\n"
    classic = """uniform sampler2D diffuseMap;
vec4 diffuseLookup(vec2 uv) { return texture(diffuseMap, uv); }
"""
    shaders = VIEW/'app_settings/shaders/class1/deferred'
    programs = {}
    for family, files in [('classic',('shadowAlphaMaskF','shadowAlphaTransF')),
                          ('pbr',('pbrShadowAlphaBlendF','pbrShadowAlphaTransF'))]:
        for trans, name in enumerate(files):
            header = common + (classic if family=='classic' else '')
            source = (shaders/(name+'.glsl')).read_text(encoding='utf-8')
            prog = ctx['program']([(0x8B31,vert),(0x8B30,header+source)])
            ctx['use'](prog)
            fn('glUniform1i',None,i,i)(location(prog,b'diffuseMap'),2)
            if not trans:
                uniform(location(prog,b'minimum_alpha'),.98)
                uniform(location(prog,b'shadow_solid_alpha'),.98)
            programs[family,trans] = prog

    def plane(prog, family, distance, transmission, width):
        # Invert the shader's attenuation curve for a neutral, known tint.
        # All panes are below the solid cutoff. An opaque core has alpha 1.
        if transmission == 0:
            alpha, albedo = 1., 1.
        else:
            alpha = .88 if transmission < .125 else .8
            x = (alpha-.8)/.18
            fade = 1-x*x*(3-2*x)
            linear = (2.75 + math.log(transmission/fade)/alpha)/2.4
            assert 0 <= linear <= 1
            albedo = linear if family=='pbr' else linear**(1/2.2)
        z = 16*(distance-.05)/((16-.05)*distance)
        uniform(location(prog,b'ndcZ'),2*z-1)
        uniform(location(prog,b'alpha'),alpha)
        uniform(location(prog,b'albedo'),albedo)
        viewport(0,0,width,128)
        draw(4,0,3)

    def render(family, opaque, panes, clip, core):
        bind(0x8D40,fb)
        mask(1,1,1,1)
        depth_mask(1)
        fn('glClearColor',None,f,f,f,f)(1,1,1,1)
        fn('glClear',None,u)(0x4100)
        mask(0,0,0,0)
        enable(0x0B71)  # GL_DEPTH_TEST
        depth_func(0x0201)  # LESS
        solid = programs[family,0]
        ctx['use'](solid)
        if opaque:
            plane(solid,family,opaque,0,64)
        for distance,tint in panes:
            plane(solid,family,distance,tint,128)

        mask(1,1,1,1)
        depth_mask(0)
        depth_func(0x0203)  # LEQUAL
        if not clip:
            disable(0x0B71)  # proposed LLGLDepthTest(GL_FALSE, GL_FALSE)
        enable(0x0BE2)  # BLEND
        fn('glBlendEquationSeparate',None,u,u)(0x8006,0x8007)  # ADD, MIN
        fn('glBlendFuncSeparate',None,u,u,u,u)(0,0x0300,1,1)  # ZERO, SRC_COLOR, ONE, ONE
        trans = programs[family,1]
        ctx['use'](trans)
        if core:
            plane(trans,family,opaque,0,64)
        for distance,tint in panes:
            plane(trans,family,distance,tint,128)
        disable(0x0BE2)
        disable(0x0B71)
        depth_mask(1)

    return render


def measure():
    ctx = runpy.run_path(str(REPO/'scripts/perf/gl_test_context.py'))
    fn, u, i, p = ctx['fn'], C.c_uint, C.c_int, C.c_void_p
    vert, base = fixture()
    # Interior of a planar tile, constant receiver depth, no surface slope.
    # Hardware bilinear footprint and stochastic rotation are left intact.
    frag = base[:base.index('uniform float range_m;')] + """
layout(location=0) out vec4 result;
void main() {
    const vec4 tile = vec4(0.,0.,128.,1./128.);
    vec2 uv = vec2(0.5 + (gl_FragCoord.x-256.)/(64.*128.), 0.5);
    float z = 16.*(4.-.05)/((16.-.05)*4.);
    float v = stSpotFilterTile(tile, vec3(uv,z), vec2(0.), 1.e-5, 1.e-5, vec2(0.), vec2(2.4));
    float t = stSampleTransTile(tile, uv, z, vec2(0.), 1.e-5).r;
    result = vec4(v*t, v, t, 1.);
}
"""
    prog = ctx['program']([(0x8B31,vert), (0x8B30,frag)])
    ctx['use'](prog)
    names = (u*3)()
    fn('glCreateTextures', None, u,i,p)(0x0DE1, 3, names)
    d, t, target = names
    for unit, name in enumerate(['proj_shadow_atlas', 'proj_shadow_trans_atlas']):
        loc = fn('glGetUniformLocation', i,u,C.c_char_p)(prog, name.encode())
        assert loc >= 0
        fn('glUniform1i', None,i,i)(loc,unit)
        fn('glBindTextureUnit',None,u,u)(unit,names[unit])
    alloc = fn('glTextureStorage2D', None, u,i,u,i,i)
    alloc(d,1,0x8CAC,128,128)     # D32F
    alloc(t,1,0x805B,128,128)     # RGBA16 UNORM
    alloc(target,1,0x8814,512,64)
    fb, vao = u(), u()
    fn('glCreateFramebuffers', None, i,p)(1,C.byref(fb))
    fn('glNamedFramebufferTexture', None, u,u,u,i)(fb,0x8CE0,target,0)
    assert fn('glCheckNamedFramebufferStatus', u,u,u)(fb,0x8D40) == 0x8CD5
    fn('glBindFramebuffer', None, u,u)(0x8D40,fb)
    fn('glCreateVertexArrays', None, i,p)(1,C.byref(vao))
    fn('glBindVertexArray', None, u)(vao)
    render = caster_passes(ctx,d,t)
    data = np.empty((64,512,4),np.float32)

    def draw(family, opaque, sheet, value, clip=True, extra=None, core=False):
        panes = [(sheet,value)] if sheet else []
        if extra:
            panes.append(extra)
        render(family,opaque,panes,clip,core)
        fn('glBindFramebuffer',None,u,u)(0x8D40,fb)
        fn('glViewport',None,i,i,i,i)(0,0,512,64)
        ctx['use'](prog)
        fn('glDrawArrays', None, u,i,i)(4,0,3)
        fn('glGetTextureImage', None, u,i,u,u,i,p)(target,0,0x1908,0x1406,data.nbytes,data.ctypes.data)
        assert np.isfinite(data).all() and ctx['gl'].glGetError() == 0
        return data[:,:,0].copy()

    return {family:compare(partial(draw,family)) for family in ('classic','pbr')}


def compare(draw):
    assert np.max(abs(draw(None,None,1)-1)) < 1e-5
    edge = draw(2,None,1)
    assert edge[:,:64].max() < 1e-5 and edge[:,-64:].min() > .99999
    rows = []
    for tint in [.0625,.125,.25,.5,.75]:
        sheet = draw(None,3,tint)
        assert np.max(abs(sheet-tint)) < 2e-5
        assert np.max(abs(draw(2,5,tint)-edge)) < 1e-5
        # At minimum filter width these two paths should give equal energy:
        # all unblocked rays cross one sheet, all blocked rays contribute 0.
        expected = edge*sheet
        near = draw(2,1,tint)
        behind = draw(2,3,tint)
        bypass = draw(2,3,tint,False)
        core = draw(2,3,tint,core=True)
        assert np.max(core-sheet) < 1e-5
        error = float(np.max(abs(behind-expected)))
        overshoot = float(np.max(behind-sheet))
        # A weaker independent lamp with constant radiance across this edge
        # raises both plateaus equally. It cannot change the excess.
        fill = .375*sheet
        combined = behind+fill
        added_excess = float(combined.max() - np.max(combined[:, -64:]))
        assert abs(overshoot-added_excess) < 1e-5
        assert np.max(abs(near-expected)) < 1e-5 and np.max(abs(bypass-expected)) < 1e-5
        assert error > .02 and np.max(abs(behind[:,-64:]-tint)) < 2e-5
        rows.append(dict(tint=tint, peak=round(float(behind.max()),6),
                         bypass_peak=round(float(bypass.max()),6),
                         core_peak=round(float(core.max()),6),
                         overshoot=round(overshoot,6), with_fill=round(added_excess,6),
                         max_error=round(error,6)))
    assert rows[1]['overshoot'] > .02
    # A wall receiving light through a front sheet must never pick up the
    # colour of a second sheet behind that wall. Inspect the wall interior.
    cases = [('front_only',(2,.6),None,[.6,.6]),
             ('rear_only',(5,.2),None,[1.,1.]),
             ('front_then_rear',(2,.6),(5,.2),[.6,.12]),
             ('rear_then_front',(5,.2),(2,.6),[.6,.12]),
             ('hidden_solid_core',(2,.6),(5,0),[.6,0.])]
    wall = {}
    for name,first,second,expected in cases:
        values = [draw(4,*first,clip,second)[:,:64] for clip in [True,False]]
        for pixels,reference in zip(values,expected):
            np.testing.assert_allclose(pixels,reference,atol=3e-5,err_msg=name)
        wall[name] = [round(float(x.mean()),6) for x in values]
    return dict(edge=rows, wall_lequal_vs_disabled=wall)


if __name__ == '__main__':
    print(json.dumps(measure(), indent=2))
