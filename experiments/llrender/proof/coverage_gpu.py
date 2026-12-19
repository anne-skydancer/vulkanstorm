# SPDX-License-Identifier: GPL-3.0-or-later
"""Fixed-location multisampling, per-plane resolution and four-read reconstruction."""
import ctypes as C
from pathlib import Path
import tempfile

import coverage_raster as cr
from split_filter import SIDE, TARGET, tr, shaders as original
import numpy as np
from room_gpu import (Renderer, FRAMEBUFFER, DEPTH_TEST, COLOUR, U, I, P, S, FLOAT, UINT,
                      VERTICES, INDICES, COMMANDS, SAMPLES, DISCARD, ELAPSED)
from replay import require, sha


def shaders():
    src = original()
    with tempfile.TemporaryDirectory(dir=tr.REPO/'.fixture-tmp/m01') as tmp:
        for name,slots,stage in [('fill',[],'vert'), ('resolveFour',[3,4,8],'frag'),
                ('resolveEight',[3,4,8],'frag'),('oneRead',[1,2,3,5,9],'vert'),
                ('fourReads',[1,2,3,5,9],'vert')]:
            src[name] = tr.build(Path(tmp),'coverage.slang',name,slots,stage,
                                 [tr.EXT] if name=='fill' else [],first_zero=(stage=='vert'))
    for name,count in [('oneRead',1),('fourReads',4)]:
        require(src[name].count('textureLod(')==count,'receiver read count changed')
    return src


def upload(g,v,tri,jobs=None):
    if jobs is None:
        jobs = np.array([[tri.size,6,0,0,0]],'u4')
    require(v.dtype==np.float32 and tri.dtype==np.uint32 and jobs.dtype==np.uint32,
            'non-native draw format')
    g._put(VERTICES,v)
    g._put(INDICES,tri)
    g._put(COMMANDS,jobs)
    return 0,len(jobs)


class Coverage:
    """One reusable 6-face resolve target. Every GPU call stays on the owning thread."""
    def __init__(self,g,src):
        self.g = g
        self.owner = 0
        self.light = self.raster = None
        fn = g.ctx['fn']
        self.src = src
        self.resolve = {n:g.ctx['program']([(0x8B31,src['fill']),(0x8B30,src[entry])])
                        for n,entry in [(4,'resolveFour'),(8,'resolveEight')]}
        self.lookup = {n:g.ctx['program']([(0x8B31,src[entry])])
                       for n,entry in [(1,'oneRead'),(4,'fourReads')]}
        self.bind = fn('glBindFramebuffer',None,U,U)
        self.texture = fn('glBindTextureUnit',None,U,U)
        self.select = fn('glBindVertexArray',None,U)
        self.arrays = fn('glDrawArraysInstanced',None,U,I,I,I)
        self.gen = fn('glGenQueries',None,I,P)
        self.free = fn('glDeleteQueries',None,I,P)
        self.tex,self.fb,self.vao,self.layers = U(),U(),U(),U()
        fn('glCreateTextures',None,U,I,P)(TARGET,1,C.byref(self.tex))
        fn('glTextureStorage3D',None,U,I,U,I,I,I)(self.tex,1,0x822F,SIDE,SIDE,6)  # RG16F
        for key in (0x2800,0x2801):
            fn('glTextureParameteri',None,U,U,I)(self.tex,key,0x2601)
        fn('glCreateFramebuffers',None,I,P)(1,C.byref(self.fb))
        fn('glNamedFramebufferTexture',None,U,U,U,I)(self.fb,COLOUR,self.tex,0)
        fn('glNamedFramebufferDrawBuffer',None,U,U)(self.fb,COLOUR)
        require(fn('glCheckNamedFramebufferStatus',U,U,U)(self.fb,FRAMEBUFFER)==0x8CD5,'coverage FBO')
        fn('glCreateVertexArrays',None,I,P)(1,C.byref(self.vao))
        fn('glCreateBuffers',None,I,P)(1,C.byref(self.layers))
        ids = np.arange(6,dtype='u4')
        fn('glNamedBufferStorage',None,U,S,P,U)(self.layers,ids.nbytes,ids.ctypes.data,0)
        fn('glVertexArrayVertexBuffer',None,U,U,U,S,I)(self.vao,0,self.layers,0,4)
        fn('glVertexArrayBindingDivisor',None,U,U,U)(self.vao,0,1)
        fn('glVertexArrayAttribIFormat',None,U,U,I,U,U)(self.vao,0,1,UINT,0)
        g.enable_attribute(self.vao,0)
        g._check('coverage page setup')

    def describe(self,raster,light,pose):
        # The proof assigns six consecutive physical layers. The table
        # validates ownership, revisions, plane and completion before use.
        g = self.g
        t = np.zeros((6,4,4),'u4')
        i = np.arange(6)
        if self.light is not light or self.raster is not raster:
            self.owner += 6
            require(self.owner+6 < 2**32,'owner wrap')
            self.light,self.raster = light,raster
        self.last_draw = raster.draws
        t[:,0] = np.column_stack((i,i+self.owner,i+12,i+20))
        t[:,2,:3] = t[:,0,1:]
        t[:,2,3] = pose
        # A request alone never publishes the previous occupant's texture.
        t[:,3] = [0xffffffff,0,42,6]
        planes = np.zeros((6,2,4),'f4')
        planes[:,0,:2] = light.slopes
        planes[:,0,2] = light.z0
        planes.view('u4')[:,1,:3] = t[:,2,1:]
        planes.view('u4')[:,1,3] = t[:,3,2]
        self.table = t
        g._put(3,planes)
        g._put(4,raster.locations)

    def commit(self,raster):
        require(raster is self.raster and raster.draws>self.last_draw,'missing current depth draw')
        self.last_draw = raster.draws
        t = self.table
        t[:,1] = t[:,0]
        t[:,3,0] = t[:,0,0]
        t[:,3,1] = t[:,2,3]

    def publish(self,raster):
        g = self.g
        self.bind(FRAMEBUFFER,self.fb)
        self.select(self.vao)
        self.texture(8,raster.tex)
        g.disable(DEPTH_TEST)
        g.use(self.resolve[raster.samples])
        self.arrays(4,0,3,6)
        self.texture(8,0)
        self.bind(FRAMEBUFFER,0)
        g._check('per-sample depth comparisons')
        self.commit(raster)

    def begin(self,points,table=None):
        require(points.dtype==np.float32 and points.shape==(len(points),4) and
                np.isfinite(points).all() and (points[:,3]>=0).all() and (points[:,3]<6).all() and
                np.equal(points[:,3],np.floor(points[:,3])).all(),'invalid query')
        g = self.g
        self.n = len(points)
        g._put(1,self.table if table is None else table)
        g._put(2,points)
        g._store(SAMPLES,8*self.n)
        self.bind(FRAMEBUFFER,0)
        self.select(self.vao)
        self.texture(9,self.tex)
        g.enable(DISCARD)

    def issue(self,reads):
        self.g.use(self.lookup[reads])
        self.arrays(0,0,self.n,1)

    def end(self):
        self.g.disable(DISCARD)
        self.select(self.g.vao)
        self.texture(9,0)
        self.g._check('coverage lookup')

    def evaluate(self,points,reads,table=None):
        self.begin(points,table)
        self.issue(reads)
        v = np.empty((self.n,2),'f4')
        g = self.g
        g.barrier(0x0200|0x2000)
        g.read(g.buffers[SAMPLES],0,v.nbytes,v.ctypes.data)
        self.end()
        return v

    def times(self,raster,work,points,reads):
        # Timings cover one six-face raster, resolution, and a single
        # receiver stream. Upload and diagnostic readbacks stay outside.
        g = self.g
        labels = ('raster','resolve','lookup')
        iters,warm = 22,6
        ids = (U*(len(labels)*iters))()
        self.gen(len(ids),ids)
        for i in range(iters):
            g.begin(ELAPSED,ids[3*i])
            raster.draw(work)
            g.end(ELAPSED)
            g.begin(ELAPSED,ids[3*i+1])
            self.publish(raster)
            g.end(ELAPSED)
            if not i:
                g._put(1,self.table)
                g._put(2,points)
                g._store(SAMPLES,8*len(points))
            self.n = len(points)
            self.texture(9,self.tex)
            g.enable(DISCARD)
            g.begin(ELAPSED,ids[3*i+2])
            self.issue(reads)
            g.end(ELAPSED)
            g.barrier(0x2000)
            self.end()
        samples = []
        for q in ids[warm*3:]:
            ns = C.c_uint64()
            g.timer(q,0x8866,C.byref(ns))
            samples.append(ns.value)
        self.free(len(ids),ids)
        g._check('GPU elapsed')
        ms = tr.stats(np.array(samples).reshape(-1,3))
        return {key:ms[:,i].tolist() for i,key in enumerate(labels)}


def cpu_filter(image,queries,cubic):
    # Direct 4 or 16 tap double-precision reference for the paired GLSL.
    x,y,_,layer = queries.astype(float).T
    ix,iy,face = map(lambda a:np.floor(a).astype(int),(x,y,layer))
    total = np.zeros((len(x),2))
    def weight(d):
        t = abs(d)
        if not cubic:
            return 1-t
        return np.where(t<1,(4-6*t*t+3*t**3)/6,(2-t)**3/6)
    taps = range(-1,3) if cubic else range(2)
    for dx in taps:
        for dy in taps:
            w = weight(x-ix-dx)*weight(y-iy-dy)
            total += image[face,iy+dy,ix+dx]*w[:,None]
    c = total[:,0]/total[:,1]
    soft = np.where(c<.125,16*c**2-64*c**3,c)
    return np.column_stack((1-c,1-soft))


def controls(g,src,gpu,n):
    from types import SimpleNamespace
    face = np.eye(4,dtype='f4')[[3,0,1,2]]
    face[0,3],face[3,3] = 1,9
    raster = cr.Raster(g,src,np.tile(face,(6,1,1)),n)
    try:
        # Slope in both directions. The first quad is the receiver
        # itself. A foreground diagonal and narrow bar cut through it.
        vertices,ids = [],[]
        def quad(a,b,line,depth):
            i = len(vertices)
            for x,y in [(a,-1),(b,-1),(b,1),(a,1)]:
                x += y*line
                z = depth+x/16+y/32
                t = 9/(1+8*z)
                vertices.append((x*t,y*t,t))
            ids.extend([i,i+1,i+2,i,i+2,i+3])
        quad(-1,1,0,.3)
        quad(-1.5,0,.25,.5)
        quad(.32,.33,-.1,.55)
        work = upload(g,np.array(vertices,'f4'),np.array(ids,'u4'))
        slope = np.tile([1/(8*SIDE),1/(16*SIDE)],(6,1)).astype('f4')
        z0 = .301-(SIDE-1)*.5*slope[0].sum()
        light = SimpleNamespace(slopes=slope,z0=z0)
        gpu.describe(raster,light,1)
        raster.draw(work)
        gpu.publish(raster)
        data = np.empty((6,SIDE,SIDE,2),'f4')
        g.texture_read(gpu.tex,0,0x8227,FLOAT,data.nbytes,data.ctypes.data)
        y,x = np.mgrid[:SIDE,:SIDE]
        refZ = z0+(x[...,None]+raster.locations[:,0])*slope[0,0]+(y[...,None]+raster.locations[:,1])*slope[0,1]
        for j in range(6):
            expected = (raster.read(j)>refZ).mean(axis=2)
            require(np.array_equal(data[j,:,:,0],expected) and (data[j,:,:,1]==1).all(),'resolved sample counts')
        rng = np.random.default_rng(42)
        xy = rng.uniform(15.5,527.5,(8192,2))
        xy[:4096,0] = (xy[:4096,1]-271.5)/4+271.5+rng.uniform(-2,2,4096)
        xy[:2] = [[15.5,15.5],[527.5,527.5]]
        q = np.column_stack((xy,z0+xy@slope[0],rng.integers(6,size=len(xy)))).astype('f4')
        errors = []
        for reads in (1,4):
            actual = gpu.evaluate(q,reads)
            exact = cpu_filter(data,q,reads==4)
            err = float(abs(actual-exact).max())
            require(err<.009 and actual.min()>=0 and actual.max()<=1,'coverage filter discrepancy')
            require((actual[:,1]>=actual[:,0]-1e-6).all() and
                    (actual[:,1]-actual[:,0]).max()<=1/54+1e-6,'toe bounds')
            errors.append(err)
        faults = 0
        for row,col in [(0,0),(0,1),(1,3),(2,1),(2,2),(2,3),(3,0),(3,1),(3,2)]:
            bad = gpu.table.copy()
            bad[:,row,col] += 1
            require((gpu.evaluate(q,4,bad)==-1).all(),'stale coverage accepted')
            faults += 1
        wrong = q.copy()
        wrong[:,2] *= .99
        require((gpu.evaluate(wrong,4)==-1).all(),'off-plane receiver accepted')
        gpu.describe(raster,light,2)
        require((gpu.evaluate(q,4)==-1).all(),'accepted skipped pose')
        raster.draw(work)
        gpu.publish(raster)
        require(np.array_equal(gpu.evaluate(q,4),actual),'failed to restore valid output')
        previous = gpu.table.copy()
        gpu.describe(raster,SimpleNamespace(slopes=slope,z0=z0),2)
        require((gpu.table[:,0,1]!=previous[:,0,1]).all() and (gpu.evaluate(q,4)==-1).all(),
                'accepted reassigned lamp')
        return dict(samples=n,texels=6*SIDE*SIDE,comparison_error=errors,rejected_faults=faults+3)
    finally:
        raster.close()


if __name__=='__main__':
    src = shaders()
    with Renderer(SIDE,SIDE) as g:
        gpu = Coverage(g,src)
        for n in (4,8):
            print(controls(g,src,gpu,n))
