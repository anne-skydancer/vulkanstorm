# SPDX-License-Identifier: GPL-3.0-or-later
"""Black-box GL comparison for an opaque edge in front of a transmitting sheet.

This adapter measures two existing viewer functions. Nothing here is an input
to the independent renderer or its reference calculations.
"""
import ctypes as C
import json
import runpy

import numpy as np

from avatar_test import REPO, fixture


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
    fn('glViewport', None, i,i,i,i)(0,0,512,64)
    upload = fn('glTextureSubImage2D', None, u,i,i,i,i,i,u,u,p)
    data = np.empty((64,512,4),np.float32)

    def z(m):
        return 16*(m-.05)/((16-.05)*m)

    def draw(opaque, sheet, value, clip=True, extra=None):
        # Model the atlas produced by multiplying RGB and retaining minimum
        # depth among sheets that pass the opaque depth test.
        depth = np.ones((128,128),np.float32)
        atlas = np.ones((128,128,4),np.float32)
        if opaque:
            depth[:,:64] = z(opaque)
        for distance, trans in [(sheet, value), extra or (None, None)]:
            if distance:
                mask = depth >= z(distance) if clip else np.ones_like(depth, bool)
                atlas[mask,:3] *= trans
                atlas[mask,3] = np.minimum(atlas[mask,3], z(distance))
        upload(d,0,0,0,128,128,0x1902,0x1406,depth.ctypes.data)
        upload(t,0,0,0,128,128,0x1908,0x1406,atlas.ctypes.data)
        fn('glDrawArrays', None, u,i,i)(4,0,3)
        fn('glGetTextureImage', None, u,i,u,u,i,p)(target,0,0x1908,0x1406,data.nbytes,data.ctypes.data)
        assert np.isfinite(data).all() and ctx['gl'].glGetError() == 0
        return data[:,:,0].copy()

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
                         overshoot=round(overshoot,6), with_fill=round(added_excess,6),
                         max_error=round(error,6)))
    assert rows[1]['overshoot'] > .02
    # A wall receiving light through a front sheet must never pick up the
    # colour of a second sheet behind that wall. Inspect the wall interior.
    wall = [float(draw(4,2,.6,clip,(5,.2))[:,:64].mean()) for clip in [True,False]]
    np.testing.assert_allclose(wall, [.6,.12], atol=2e-5)
    return dict(edge=rows, wall_depth_tested=round(wall[0],6), wall_bypassed=round(wall[1],6))


if __name__ == '__main__':
    print(json.dumps(measure(), indent=2))
