# SPDX-License-Identifier: GPL-3.0-or-later
"""Native GL viewer caster stages. Analytic sample coverage and optional recorded geometry."""
import argparse
from contextlib import contextmanager
import ctypes as C
import json
from pathlib import Path
import runpy
import tempfile
from unittest.mock import patch

import triangle_replay as tr
import numpy as np
import point_rays
from replay import require, sha
from room_gpu import B, U, I, P, S, FLOAT, UINT, FRAMEBUFFER, COLOUR, BLEND, DEPTH_TEST

SIDE, N = 544, 8
MID, SCALE = SIDE/2, 256
TARGET = tr.TARGET.with_name('viewer-caster.json')
IMAGE = np.array([[64,128],[192,255]],'u1')
RGBA, RED = 0x1908,0x1903
MS_ARRAY, ARRAY, TEX2D = 0x9102,0x8C1A,0x0DE1


def shaders():
    src = {}
    scratch = tr.REPO/'.fixture-tmp/m01'
    scratch.mkdir(exist_ok=True,parents=True)
    with tempfile.TemporaryDirectory(dir=scratch) as work:
        for name,slots,stage in [('viewerCast',[0],'vert'),('viewerOpacity',[11],'frag'),
                ('viewerResolve',[0,12],'frag'),('viewerLookup',[13],'frag'),('fill',[],'vert')]:
            src[name] = tr.build(Path(work),'coverage.slang' if name=='fill' else 'viewer_caster.slang',
                    name,slots,stage,[tr.EXT] if stage=='vert' else [],first_zero=(name=='fill'))
    require(src['viewerLookup'].count('textureLod(')==4 and
            'sample layout(' in src['viewerOpacity'],'sample interpolation or tap count changed')
    header = (tr.HERE/'generated/viewer_caster.inl').read_text(encoding='utf-8')
    shader = (tr.HERE/'generated/compositeShadow.frag').read_text(encoding='utf-8')
    for name in ('viewerCast','viewerOpacity','viewerResolve','fill'):
        require('char '+name+'[] = R"GLSL('+src[name]+')GLSL";' in header,'generated stage drift')
    lookup = src['viewerLookup']
    require(lookup[lookup.index('uniform sampler2DArray'):lookup.index('layout(location = 0)')] in shader,
            'generated lookup drift')
    return src


@contextmanager
def context():
    with patch('sys.argv',['gl_test_context.py']):
        ctx = runpy.run_path(str(tr.REPO/'scripts/perf/gl_test_context.py'))
    try:
        yield ctx
    finally:
        ctx['gl'].wglMakeCurrent(None,None)
        ctx['gl'].wglDeleteContext(ctx['context'])
        ctx['user'].ReleaseDC(ctx['window'],ctx['hdc'])
        ctx['user'].DestroyWindow(ctx['window'])


class Driver:
    """One run owns the context and all its objects. No compute stage or depth attachment."""
    def __init__(self,ctx,src):
        self.ctx = ctx
        fn = ctx['fn']
        def link(v,f):
            return ctx['program']([(0x8B31,src[v]),(0x8B30,src[f])])
        self.cast = link('viewerCast','viewerOpacity')
        self.resolve = link('fill','viewerResolve')
        self.lookup = link('fill','viewerLookup')
        self.use = ctx['use']
        self.bind = fn('glBindFramebuffer',None,U,U)
        self.select = fn('glBindVertexArray',None,U)
        self.texture = fn('glBindTextureUnit',None,U,U)
        self.enable = fn('glEnable',None,U)
        self.disable = fn('glDisable',None,U)
        self.clear = fn('glClearBufferfv',None,U,I,P)
        self.upload = fn('glNamedBufferData',None,U,S,P,U)
        self.draw = fn('glDrawElementsInstanced',None,U,I,U,P,I)
        self.fill = fn('glDrawArraysInstanced',None,U,I,I,I)
        self.read = fn('glGetTextureImage',None,U,I,U,U,I,P)

        # Viewer clip convention. Use sample-qualified UV and height, no alpha-to-coverage.
        fn('glViewport',None,I,I,I,I)(0,0,SIDE,SIDE)
        fn('glClipControl',None,U,U)(0x8CA1,0x935E)
        for state in (DEPTH_TEST,0x0B44,0x0BD0,0x809E,0x8DB9):
            self.disable(state)
        self.enable(0x809D)  # MULTISAMPLE
        fn('glBlendEquation',None,U)(0x8008)  # MAX
        fn('glBlendFunc',None,U,U)(1,1)

        def texture(kind,filtering=None):
            handle = U()
            fn('glCreateTextures',None,U,I,P)(kind,1,C.byref(handle))
            if filtering:
                param = fn('glTextureParameteri',None,U,U,I)
                for key in (0x2800,0x2801):
                    param(handle,key,filtering)
                for key in (0x2802,0x2803):
                    param(handle,key,0x812F)
            return handle.value
        self.raw,self.map,self.filtered = texture(MS_ARRAY),texture(ARRAY,0x2601),texture(ARRAY)
        fn('glTextureStorage3DMultisample',None,U,I,U,I,I,I,B)(self.raw,N,0x822B,SIDE,SIDE,6,1)
        for handle,fmt in [(self.map,0x881A),(self.filtered,0x822E)]:
            fn('glTextureStorage3D',None,U,I,U,I,I,I)(handle,1,fmt,SIDE,SIDE,6)
        image = self.image = texture(TEX2D,0x2600)
        rgba = np.zeros((2,2,4),'u1')
        rgba[:,:,3] = IMAGE
        fn('glTextureStorage2D',None,U,I,U,I,I)(image,1,0x8058,2,2)
        fn('glTextureSubImage2D',None,U,I,I,I,I,I,U,U,P)(image,0,0,0,2,2,RGBA,0x1401,rgba.ctypes.data)
        self.texture(11,image)
        self.fb = (U*3)()
        fn('glCreateFramebuffers',None,I,P)(3,self.fb)
        for f,t in zip(self.fb,[self.raw,self.map,self.filtered]):
            fn('glNamedFramebufferTexture',None,U,U,U,I)(f,COLOUR,t,0)
            require(fn('glCheckNamedFramebufferStatus',U,U,U)(f,FRAMEBUFFER)==0x8CD5,'invalid caster FBO')
        self.bind(FRAMEBUFFER,self.fb[0])
        count = I()
        fn('glGetIntegerv',None,U,P)(0x80A9,C.byref(count))
        require(count.value==N,'wrong RG8 multisample count')
        locations = np.empty((N,2),'f4')
        for i,p in enumerate(locations):
            fn('glGetMultisamplefv',None,U,U,P)(0x8E50,i,p.ctypes.data)
        require(len(np.unique(locations,axis=0))==N and ((locations>=0)&(locations<1)).all(),
                'bad sample locations')
        self.locations = locations

        vao,buf = (U*2)(),(U*4)()
        fn('glCreateVertexArrays',None,I,P)(2,vao)
        fn('glCreateBuffers',None,I,P)(4,buf)
        self.geom,self.full = vao
        self.ubo,self.vertices,self.indices,layers = buf
        self.put(layers,np.arange(6,dtype='u4'))
        fn('glBindBufferBase',None,U,U,U)(0x8A11,0,self.ubo)
        vertex = fn('glVertexArrayVertexBuffer',None,U,U,U,S,I)
        bind = fn('glVertexArrayAttribBinding',None,U,U,U)
        enable = fn('glEnableVertexArrayAttrib',None,U,U)
        for v,loc in [(self.geom,3),(self.full,0)]:
            vertex(v,1,layers,0,4)
            fn('glVertexArrayBindingDivisor',None,U,U,U)(v,1,1)
            fn('glVertexArrayAttribIFormat',None,U,U,I,U,U)(v,loc,1,UINT,0)
            bind(v,loc,1)
            enable(v,loc)
        vertex(self.geom,0,self.vertices,0,32)
        for loc,(size,offset) in enumerate([(3,0),(2,12),(3,20)]):
            fn('glVertexArrayAttribFormat',None,U,U,I,U,B,U)(self.geom,loc,size,FLOAT,0,offset)
            bind(self.geom,loc,0)
            enable(self.geom,loc)
        fn('glVertexArrayElementBuffer',None,U,U)(self.geom,self.indices)
        self.check('driver initialisation')

    def check(self,where):
        code = self.ctx['gl'].glGetError()
        require(code==0,f'{where}: GL error {hex(code)}')

    def put(self,handle,data):
        require(data.flags.c_contiguous,'noncontiguous input')
        self.upload(handle,data.nbytes,data.ctypes.data,0x88E4)

    def run(self,light,floor,v,tri,near=.05,far=9):
        settings = np.zeros((10,4),'f4')
        settings[0] = [*light,far]
        settings[1,:2] = floor,near
        settings[2:,:2] = self.locations-.5
        self.put(self.ubo,settings)
        self.put(self.vertices,np.ascontiguousarray(v,'f4'))
        self.put(self.indices,np.ascontiguousarray(tri,'u4'))
        self.bind(FRAMEBUFFER,self.fb[0])
        self.clear(0x1800,0,(C.c_float*4)())
        self.select(self.geom)
        self.use(self.cast)
        self.enable(BLEND)
        self.draw(4,tri.size,UINT,None,6)
        self.disable(BLEND)
        self.select(self.full)
        for i,(program,unit,tex) in enumerate([(self.resolve,12,self.raw),(self.lookup,13,self.map)],1):
            self.bind(FRAMEBUFFER,self.fb[i])
            self.use(program)
            self.texture(unit,tex)
            self.fill(4,0,3,6)
            self.texture(unit,0)
        self.bind(FRAMEBUFFER,0)
        raw = np.empty((6,SIDE,SIDE,4),'f4')
        vis = np.empty(raw.shape[:3],'f4')
        for tex,fmt,out in [(self.map,RGBA,raw),(self.filtered,RED,vis)]:
            self.read(tex,0,fmt,FLOAT,out.nbytes,out.ctypes.data)
        self.check('multisample draw, resolve and lookup')
        require(np.isfinite(raw).all() and np.isfinite(vis).all(),'nonfinite coverage')
        return raw,vis


def reconstruction(raw,vis):
    # At texel centres the positive cubic is [1 4 1]/6. Integrate nine
    # individual texels independently of pairTaps and hardware interpolation.
    data = raw[:,:,:,:3]
    for axis in (1,2):
        a,b = [np.take(data,np.clip(np.arange(SIDE)+offset,0,SIDE-1),axis) for offset in (-1,1)]
        data = (a+4*data+b)/6
    valid = (data[...,1]>0)&(data[...,2]==0)
    require(np.array_equal(vis==-1,~valid),'unknown or invalid samples leaked into lookup')
    shadow = np.clip(data[...,0][valid]/data[...,1][valid],0,1)
    onset = np.minimum(8*shadow,1)
    diff = np.abs(vis[valid]-(1-shadow*onset*(2-onset)))
    # Allow one UNORM8 step for bilinear arithmetic near a clipped denominator.
    require(diff.max()<=1/255,'four-read reconstruction error '+str(diff.max()))
    return dict(valid=int(valid.sum()),fallback=int((~valid).sum()),max_abs=float(diff.max()))


def direction(face,u,v):
    # Independent ray directions in the viewer order down, +X, -X, +Y, -Y, up.
    return np.array([(u,v,-1),(1,v,u),(-1,v,-u),(u,1,v),(u,-1,-v),(-u,v,1)][face])


def controls(g):
    light = np.array([.625,-.25,4])
    v,tri = [],[]
    def card(face,d,rect,mode=0,alpha=1,cutoff=.5):
        x0,y0,x1,y1 = rect
        i = len(v)
        for s,t in [(0,0),(1,0),(1,1),(0,1)]:
            u,w = ((np.array([x1 if s else x0,y1 if t else y0])-MID)/SCALE)
            v.append([*(light+d*direction(face,u,w)),s,t,mode,alpha,cutoff])
        tri.extend([[i,i+1,i+2],[i+2,i+3,i]])
    # All four side planes cross the floor at subpixel depth. Their visible
    # strips also cross the far clip of the receiver, at a different slope.
    for face in range(1,5):
        card(face,6,(50,50,494,494))
    card(0,2,(40,40,120.53125,125))
    card(0,3,(56,64,76,86),3)  # Unknown behind a solid survives GL_MAX.
    card(0,2,(148,40,248,140),1,.8)
    card(0,2,(148,40,248,140),1,.4)
    card(0,2,(275,40,375,140),2,.8)
    card(0,2,(400,40,490,140),3)
    card(0,4,(50,200,125,300))   # on the receiver
    card(0,4.5,(150,200,225,300))
    card(0,.02,(250,200,325,300))
    card(0,11,(350,200,425,300))
    # UV boundary cuts a texel. The entire rectangle lies in front of the plane.
    card(0,2,(148,320,249.0625,420),2,1,.4)
    v,tri = np.array(v,'f4'),np.array(tri,'u4')
    raw,vis = g.run(light,0,v,tri)
    rev,rv = g.run(light,0,v,np.vstack((tri[::-1,::-1],tri)))
    require(np.array_equal(raw,rev) and np.array_equal(vis,rv),'order or flipped duplicate changed coverage')

    expected = np.zeros_like(raw)
    expected[0,:,:,1] = 1
    y,x = np.ogrid[:SIDE,:SIDE]
    for dx,dy in g.locations.astype(float):
        px,py = x+dx,y+dy
        for face,z in enumerate(((px-MID)/SCALE,(MID-px)/SCALE,(py-MID)/SCALE,(MID-py)/SCALE),1):
            hit = z < -4/9
            expected[face,:,:,1] += hit/N
            expected[face,:,:,0] += (hit & (z > -4/6) & (x>=50)&(x<494)&(y>=50)&(y<494))/N
        expected[0,40:125,:,0] += ((px>=40)&(px<120.53125))/N
        expected[0,64:86,56:76,2] += 1/N
        expected[0,40:140,400:490,2] += 1/N
        for x0,y0,x1,factor,threshold in [(148,40,248,.8,None),(275,40,375,.8,.5),(148,320,249.0625,1,.4)]:
            a = IMAGE[(py>=y0+50).astype(int),(px>=(x0+x1)/2).astype(int)]/255*factor
            a = np.rint(a*255)/255 if threshold is None else a>=threshold
            expected[0,:,:,0] += (a*(px>=x0)*(px<x1)*(py>=y0)*(py<y0+100))/N
    diff = np.abs(raw-expected)
    require(diff.max()<=.0005,'RG8 sample coverage mismatch '+str((diff.max(),np.unravel_index(diff.argmax(),diff.shape))))
    require((raw[0,64:86,56:76,:3]==1).all() and (vis[0,64:86,56:76]==-1).all(),'unknown under solid')
    partial = ((raw[...,0]>0)&(raw[...,0]<1)).sum(axis=(1,2))
    require((partial[:5]>0).all() and (raw[5]==0).all(),'missing physical sample cuts')
    cleared,cv = g.run(light,0,v,tri[:0])
    require(not cleared[...,[0,2,3]].any() and np.array_equal(cleared[...,1],raw[...,1]) and
            (cv[0]==1).all(),'stale coverage on empty frame')
    return dict(max_abs=float(diff.max()),texels=int(vis.size),partial=partial.tolist(),
                unknown_under_solid=20*22,duplicate_reversed_equal=True,cleared=True,
                lookup=reconstruction(raw,vis))



def linear_repeat(g):
    # Match the viewer sampler on unit 11 independently of the discontinuous
    # nearest-filtered control. Two UV spans over a repeating 0..1..0 ramp.
    fn = g.ctx['fn']
    sampler = U()
    fn('glCreateSamplers',None,I,P)(1,C.byref(sampler))
    for key in (0x2800,0x2801,0x2802,0x2803):
        fn('glSamplerParameteri',None,U,U,I)(sampler,key,0x2601 if key<0x2802 else 0x2901)
    rgba = np.zeros((2,2,4),'u1')
    rgba[:,1,3] = 255
    fn('glTextureSubImage2D',None,U,I,I,I,I,I,U,U,P)(g.image,0,0,0,2,2,RGBA,0x1401,rgba.ctypes.data)
    fn('glBindSampler',None,U,U)(11,sampler)
    v,tri = [],[]
    for mode in (1,2):
        i = len(v)
        for s,t in [(0,0),(1,0),(1,1),(0,1)]:
            p = (np.array([80.03125+32*s,90*mode+64*t])-MID)/SCALE
            v.append([*(2*p),2,1.25+2*s,.25,mode,1,.5])
        tri.extend([[i,i+1,i+2],[i+2,i+3,i]])
    raw,vis = g.run([0,0,4],0,np.array(v,'f4'),np.array(tri,'u4'))
    fn('glBindSampler',None,U,U)(11,0)
    fn('glDeleteSamplers',None,I,P)(1,C.byref(sampler))
    phase = (np.arange(32)[:,None]+g.locations[:,0]-.03125)/8%2
    ramp = np.minimum(phase,2-phase)
    err = np.abs(raw[0,90:154,80:112,0]-ramp.mean(axis=1)).max()
    mask = (ramp>=.5).mean(axis=1)
    require(err<1/255 and (raw[0,180:244,80:112,0]==mask).all(),'linear repeat or mask mismatch')
    return dict(max_abs=float(err),mask_exact=True,lookup=reconstruction(raw,vis))


def recorded(g,path):
    with np.load(path,allow_pickle=False) as data:
        xyz,tri,floor = data['v'],data['tri'],float(data['ground'])
    require(len(tri)>0 and tri.max()<len(xyz) and xyz[:,2].min()>floor+.001,
            'unsupported geometry for the 1 mm ray exclusion')
    v = np.zeros((len(xyz),8),'f4')
    v[:,:3] = xyz
    views = []
    # Each lamp sees this entire pose in one face. Cover the bottom and
    # each side, without importing either the shader projection or its cuts.
    for face,centre in enumerate([(-2.2,-1.45,5.75),(-3.25,.25,1.3),(3.25,.25,1.3),
                                  (.25,-3.25,1.3),(.25,3.25,1.3)]):
        light = np.array(centre,'f4')
        raw,vis = g.run(light,floor,v,tri)
        forward = direction(face,0,0)
        across,up = direction(face,1,0)-forward,direction(face,0,1)-forward
        rays = xyz.astype(float)-light
        proj = MID+SCALE*(rays@np.stack([across,up],axis=1))/(rays@forward)[:,None]
        lo = np.floor(proj.min(axis=0)).astype(int)-1
        hi = np.ceil(proj.max(axis=0)).astype(int)+1
        require((lo>=0).all() and (hi<=SIDE).all(),'unexpected face overlap')
        x0,y0 = lo
        x1,y1 = hi
        y,x = np.mgrid[y0:y1,x0:x1]
        uv = (np.stack([x,y],axis=-1)[:,:,None,:]+g.locations-MID)/SCALE
        ray = forward+uv[...,0:1]*across+uv[...,1:]*up
        distance = (float(np.float32(floor))-light[2])/np.minimum(-1e-10,ray[...,2])
        points = light+distance[...,None]*ray
        valid = (distance>.05)&(distance<9)
        blocked = np.zeros(valid.shape,bool)
        blocked[valid] = point_rays.blocked(xyz[tri],light[None,:],points[valid])[0]
        expected = blocked.sum(axis=-1)
        gpu = raw[face,y0:y1,x0:x1]
        require(np.array_equal(gpu[...,1]*N,valid.sum(axis=-1)),'receiver clipping mismatch')
        require(gpu[...,0].sum()==raw[...,0].sum() and not raw[...,2:].any(),'unexpected face or channel')
        diff = np.abs(gpu[...,0]*N-expected)
        require(expected.sum()>0 and diff.sum()<.005*expected.sum(),'recorded sample count mismatch')
        views.append(dict(face=face,receiver_rays=int(valid.sum()),blocked_rays=int(expected.sum()),
                          gpu_blocked_votes=int(gpu[...,0].sum()*N),abs_vote_difference=int(diff.sum()),
                          different_texels=int(np.count_nonzero(diff)),lookup=reconstruction(raw,vis)))
    return dict(sha256=sha(path.read_bytes()),vertices=len(xyz),triangles=len(tri),views=views)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    parser.add_argument('--geometry',type=Path,help='private comp-17.npz from composite_caster')
    args = parser.parse_args()
    src = shaders()
    with context() as ctx:
        g = Driver(ctx,src)
        report = dict(gl=ctx['get_string'](0x1F02).decode(),device=ctx['get_string'](0x1F01).decode(),
                      glsl_sha256={k:sha(v.encode()) for k,v in src.items()},
                      source_sha256=sha((tr.HERE/'viewer_caster.slang').read_bytes()),
                      layers=6,side=SIDE,interior=512,samples=N,locations=g.locations.tolist(),
                      raster='RG8, fixed locations, MAX, two-sided, sample-qualified UV and height',
                      resolve='RGBA16F',lookup='R32F, four bilinear reads at integer texel centres',
                      controls=controls(g),linear_repeat=linear_repeat(g))
        if args.geometry:
            report['recorded'] = recorded(g,args.geometry)
        report['limits'] = ('Offscreen raster stages only. Synthetic floor, lights and alpha texture. '
            'Recorded geometry treated opaque. Ray error compares eight-vote totals per texel, '
            'not sample order. No live viewer bindings, scheduling, GL state restoration or FPS claim.')
    output = json.dumps(report,indent=2,allow_nan=False)+'\n'
    if args.record:
        require(args.geometry is not None,'use --geometry for the full evidence')
        TARGET.write_text(output,encoding='utf-8')
    print(output)


if __name__=='__main__':
    main()
