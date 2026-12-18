# SPDX-License-Identifier: GPL-3.0-or-later
"""Inside-out raster test. Distances in metres, Y up. No viewer code or scene data."""
import ctypes as C
import itertools
import math

import numpy as np

from vectors import BASIS, LAYERS, REV, SIDE, check

SEGMENTS = 512
RADIUS = .5
HALF_HEIGHT = .625
FAR = 16.
FABRIC = np.array([.82,.55,.28])
BAND = np.array([.22,.11,.08])


def cylinder():
    theta = np.arange(SEGMENTS)*2*math.pi/SEGMENTS
    lower = np.column_stack((RADIUS*np.cos(theta),np.full(SEGMENTS,-HALF_HEIGHT),RADIUS*np.sin(theta)))
    upper = lower.copy()
    upper[:,1] = HALF_HEIGHT
    # Outward winding, viewed from the back by the source at the origin.
    a,b = np.roll(lower,-1,axis=0),np.roll(upper,-1,axis=0)
    return np.stack((lower,upper,a, a,upper,b),axis=1).reshape(-1,3).astype(np.float32)


def analytic(n):
    # Rays are scaled to unit axial depth. Intersect the circular side and
    # reject exits through either opening, independently of tessellation.
    y,x = np.mgrid[:n,:n]
    u,v = (2*x+1)/n-1,(2*y+1)/n-1
    result = np.ones((6,n,n,4))
    for face,(forward,right,up) in enumerate(BASIS):
        ray = forward + u[...,None]*np.array(right) + v[...,None]*np.array(up)
        axial = RADIUS / np.hypot(ray[:,:,0],ray[:,:,2])
        h = np.abs(ray[:,:,1]*axial)
        side = h < HALF_HEIGHT
        result[face,side,:3] = FABRIC
        result[face,(h >= .30) & (h < .375),:3] = BAND
        result[face,side,3] = axial[side]/FAR
    return result


def raster(dev, vertex, fragment):
    ctx = dev.ctx
    fn,u,i,p,f = ctx['fn'],C.c_uint,C.c_int,C.c_void_p,C.c_float
    prog = ctx['program']([(0x8B31,vertex),(0x8B30,fragment)])
    dev.use(prog)
    verts = cylinder()
    buf,vao,fb,dense = u(),u(),u(),u()
    fn('glCreateBuffers',None,i,p)(1,C.byref(buf))
    dev.allocate(buf,verts.nbytes,verts.ctypes.data,0x88E4)
    fn('glCreateVertexArrays',None,i,p)(1,C.byref(vao))
    fn('glBindVertexArray',None,u)(vao)
    fn('glBindBuffer',None,u,u)(0x8892,buf)
    fn('glEnableVertexAttribArray',None,u)(0)
    fn('glVertexAttribPointer',None,u,i,u,C.c_ubyte,i,p)(0,3,0x1406,0,12,None)
    fn('glCreateTextures',None,u,i,p)(0x8C1A,1,C.byref(dense))
    fn('glTextureStorage3D',None,u,i,u,i,i,i)(dense,1,0x805B,2*SIDE,2*SIDE,6)
    fn('glCreateFramebuffers',None,i,p)(1,C.byref(fb))
    bind = fn('glBindFramebuffer',None,u,u)
    bind(0x8D40,fb)
    fn('glClipControl',None,u,u)(0x8CA1,0x935F)  # lower left, zero to one
    for state in (0x0B44,0x0B71,0x0BE2,0x0BD0):  # cull, depth, blend, dither
        fn('glDisable',None,u)(state)
    attach = fn('glNamedFramebufferTextureLayer',None,u,u,u,i,i)
    complete = fn('glCheckNamedFramebufferStatus',u,u,u)
    draw = fn('glDrawArrays',None,u,i,i)
    viewport = fn('glViewport',None,i,i,i,i)
    clear = fn('glClearBufferfv',None,u,i,p)
    page = fn('glVertexAttribI1ui',None,u,u)

    def render(texture, layer, slot, n):
        attach(fb,0x8CE0,texture,0,layer)
        check(complete(fb,0x8D40)==0x8CD5,'shade framebuffer')
        viewport(0,0,n,n)
        clear(0x1800,0,(f*4)(1,1,1,1))
        page(1,slot)
        draw(4,0,len(verts))

    # Fresh full faces and separately projected shuffled fine and root tiles.
    for face in range(6):
        render(dense,face,24+face,2*SIDE)
    for slot,layer in enumerate(LAYERS):
        render(dev.maps[1],layer,slot,SIDE)
    bind(0x8D40,0)

    def pixels(texture, layers, n):
        data = np.empty((layers,n,n,4),np.uint16)
        fn('glGetTextureImage',None,u,i,u,u,i,p)(texture,0,0x1908,0x1403,data.nbytes,data.ctypes.data)
        check(ctx['gl'].glGetError()==0,'shade readback')
        return data

    tiles = pixels(dev.maps[1],60,SIDE)[LAYERS]
    fine = tiles[:24].reshape(6,2,2,SIDE,SIDE,4).transpose(0,1,3,2,4,5).reshape(6,2*SIDE,2*SIDE,4)
    return pixels(dense,6,2*SIDE),fine,tiles[24:]


def verify(dev, vertex, fragment):
    # Populate depth and page ownership first. The GPU alone writes the exits.
    pages = np.array([[layer | (1<<8) | (layer<<10),*REV] for layer in LAYERS],np.uint32)
    dev.upload_pages(pages,np.zeros((30,SIDE,SIDE),np.float32),np.zeros((60,SIDE,SIDE,4),np.uint16))
    dense,fine,root = raster(dev,vertex,fragment)
    stats = {}
    for name,pixels in [('dense',dense),('fine',fine),('root',root)]:
        ref = analytic(pixels.shape[1])
        err = abs(pixels.astype(float)/65535-ref)
        rgb = float(err[:,:,:,:3].max())
        mm = float(err[:,:,:,3].max()*FAR*1000)
        # Compare with a circular surface, including polygon approximation,
        # raster interpolation and rounding to RGBA16. Allow at most one
        # stored code of total error per component. A hole still fails RGB.
        check(rgb <= 1/65535 and mm <= FAR*1000/65535,'exit mismatch',name,rgb,mm,
              np.sum(np.any(err[:,:,:,:3] > 1/65535,axis=3)))
        stats[name] = dict(texels=int(pixels.size//4),max_rgb_error=round(rgb,8),max_depth_mm=round(mm,5))
    delta = np.abs(fine.astype(int)-dense.astype(int))
    check(not delta.any(),'dense/paged disagreement',delta.max(axis=(0,1,2)))
    # 6 axes, 12 edge midpoints and 8 corners. The poles see openings.
    dirs = np.array([v for v in itertools.product((-1,0,1),repeat=3) if any(v)],float)
    expected = np.tile(FABRIC,(len(dirs),1))
    expected[np.hypot(dirs[:,0],dirs[:,2]) == 0] = 1
    # At a cube corner the ray reaches the darker band at h = .5/sqrt(2).
    expected[(np.abs(dirs).sum(axis=1)==3)] = BAND
    dev.inputs(np.vstack((dirs*.2,dirs*2)))
    rgb,status = dev.resolve()
    check(not status.any(),'missing shade page')
    np.testing.assert_allclose(rgb[:26],1,rtol=0,atol=2e-5)
    np.testing.assert_allclose(rgb[26:],expected,rtol=0,atol=2e-5)
    # On a floor 2 m below the bulb the opening radius is 1.6 m.
    # The band covers radii 2.667 to 3.333 m. Avoid the filter transitions.
    floor = [(r*math.cos(a),-2,r*math.sin(a))
             for r in (0.,1.,2.,3.,4.) for a in np.arange(64)*math.pi/32]
    dev.inputs(floor)
    ground,status = dev.resolve()
    check(not status.any(),'missing floor support')
    target = np.repeat([np.ones(3),np.ones(3),FABRIC,BAND,FABRIC],64,axis=0)
    np.testing.assert_allclose(ground,target,rtol=0,atol=2e-5)
    return dict(segments=SEGMENTS,radius_m=RADIUS,half_height_m=HALF_HEIGHT,
                raster=stats,dense_paged_max_codes=delta.max(axis=(0,1,2)).tolist(),
                inside_outside_directions=len(dirs),floor_receivers=len(floor),
                floor_peak_error=round(float(np.max(abs(ground-target))),8))
