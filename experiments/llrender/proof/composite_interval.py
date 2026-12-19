# SPDX-License-Identifier: GPL-3.0-or-later
"""One 8x transmission interval per plane sample, one four-read receiver decision."""
import ctypes as C
from dataclasses import replace
from pathlib import Path
import tempfile
from types import SimpleNamespace

import composite_gpu
import composite_mask as mask
import numpy as np
from replay import require
from room_gpu import B, BLEND, COLOUR, DEPTH_TEST, FRAMEBUFFER, FRAME, SSBO, U, I, P, UINT

cg = composite_gpu.cg
SIZE = cg.SIDE
GL_ADD, GL_MIN, SRC_COLOUR = 0x8006,0x8007,0x0300


def shaders():
    src = {**composite_gpu.shaders(),**mask.stages()}
    with tempfile.TemporaryDirectory(dir=cg.tr.REPO/'.fixture-tmp/m01') as tmp:
        for name,slots in [('groundDepth',[3,4]),('opacityPixel',[2,6]),('sumInterval',[3,4,8])]:
            src[name] = cg.tr.build(Path(tmp),'composite_opacity.slang',name,slots,'frag')
        src['routedGround'] = cg.tr.build(Path(tmp),'composite_receiver.slang','routedGround',
                                        [0,1,2,3,5,10],'vert',first_zero=True)
    require(src['routedGround'].count('textureLod(')==4 and
            'gl_SampleID' in src['groundDepth'] and 'sample layout' in src['opacityPixel'],
            'lost four reads or sample shading')
    return src


def encode(materials):
    # The first member is the interval shader operation. A mode 3 has no
    # source data to sample. Ignore that texture only for the explicit bounds.
    normalized = []
    for mode,s in materials:
        require(mode in (0,1,2,3,4),'invalid interval operation')
        normalized.append(replace(s,alpha=2 if mode in (1,2,4) else 0))
    rows,images = mask.pack(normalized)
    rows[:,7] = [mode for mode,s in materials]
    return rows,images


class Interval:
    """One reusable scratch colour attachment and one resolved map for all test lamps."""
    def __init__(self,gpu):
        self.gpu = gpu
        g = gpu.g
        fn = g.ctx['fn']
        src = gpu.src
        def program(vert,frag):
            return g.ctx['program']([(0x8B31,src[vert]),(0x8B30,src[frag])])
        self.init = program('fill','groundDepth')
        self.accum = program('maskVertex','opacityPixel')
        self.sum = program('fill','sumInterval')
        self.route = g.ctx['program']([(0x8B31,src['routedGround'])])
        self.interval,self.map,self.fb = U(),U(),U()
        fn('glCreateTextures',None,U,I,P)(cg.cr.MS_ARRAY,1,C.byref(self.interval))
        fn('glTextureStorage3DMultisample',None,U,I,U,I,I,I,B)(
            self.interval,8,0x822F,SIZE,SIZE,6,1)  # RG16F
        fn('glCreateTextures',None,U,I,P)(cg.TARGET,1,C.byref(self.map))
        fn('glTextureStorage3D',None,U,I,U,I,I,I)(self.map,1,0x881A,SIZE,SIZE,6)  # RGBA16F
        for key in (0x2800,0x2801):
            fn('glTextureParameteri',None,U,U,I)(self.map,key,0x2601)
        fn('glCreateFramebuffers',None,I,P)(1,C.byref(self.fb))
        self.attach = fn('glNamedFramebufferTexture',None,U,U,U,I)
        self.draw_buffer = fn('glNamedFramebufferDrawBuffer',None,U,U)
        self.complete = fn('glCheckNamedFramebufferStatus',U,U,U)
        self.attach(self.fb,COLOUR,self.map,0)
        self.draw_buffer(self.fb,COLOUR)
        require(self.complete(self.fb,FRAMEBUFFER)==0x8CD5,'interval resolve incomplete')
        self.depth = fn('glDepthFunc',None,U)
        self.blend = fn('glBlendFuncSeparate',None,U,U,U,U)
        self.equation = fn('glBlendEquation',None,U)
        self.white = (C.c_float*4)(1,1,1,1)
        self.base = fn('glBindBufferBase',None,U,U,U)
        self.valid = False
        g._check('interval setup')

    def raster(self,faces):
        r = cg.cr.Raster(self.gpu.g,self.gpu.src,faces,8)
        self.attach(r.fb,COLOUR,self.interval,0)
        self.draw_buffer(r.fb,COLOUR)
        require(self.complete(r.fb,FRAMEBUFFER)==0x8CD5,'interval MSAA framebuffer incomplete')
        return r

    def draw(self,r,work,product):
        gpu = self.gpu
        g = gpu.g
        self.valid = False
        gpu.bind(FRAMEBUFFER,r.fb)
        gpu.select(gpu.vao)
        g.enable(cg.cr.MULTISAMPLE)
        g.disable(0x0B44)
        g.disable(BLEND)
        g.enable(DEPTH_TEST)
        self.depth(0x0207)  # ALWAYS, including near and far values
        g.write(1)
        self.draw_buffer(r.fb,0)
        g.use(self.init)
        gpu.arrays(4,0,3,6)
        self.draw_buffer(r.fb,COLOUR)
        self.depth(0x0204)  # GREATER
        g.clear(0x1800,0,C.byref(self.white))
        gpu.select(r.vaos[0])
        self.base(SSBO,FRAME,r.buffers[0])
        g.write(0)
        g.enable(BLEND)
        self.equation(GL_ADD if product else GL_MIN)
        self.blend(0,SRC_COLOUR,0,1)
        g.use(self.accum)
        g.elements(4,UINT,*work,0)
        g.disable(BLEND)
        self.equation(GL_ADD)
        self.blend(0x0302,0x0303,1,0x0303)
        g.write(1)
        self.base(SSBO,FRAME,g.buffers[FRAME])
        gpu.bind(FRAMEBUFFER,self.fb)
        gpu.select(gpu.vao)
        gpu.texture(8,self.interval)
        g.disable(DEPTH_TEST)
        g.use(self.sum)
        gpu.arrays(4,0,3,6)
        gpu.texture(8,0)
        gpu.bind(FRAMEBUFFER,0)
        g._check('scalar transmission')
        r.draws += 1
        gpu.commit(r)
        self.valid = gpu.table

    def evaluate(self,q,records=None,table=None,original=False):
        gpu = self.gpu
        g = gpu.g
        require(self.valid is gpu.table,'no current publication')
        original_map = gpu.tex
        try:
            gpu.tex = self.map
            if original:
                return gpu.evaluate(q,4,table)[:,1]
            if records is None:
                records = inputs(len(q))
            require(records.shape==(len(q),4) and records.dtype==np.uint32,'receiver records')
            gpu.begin(q,table)
            g._put(FRAME,records)
            gpu.texture(10,self.map)
            g.use(self.route)
            gpu.arrays(0,0,len(q),1)
            out = np.empty((len(q),2),'f4')
            g.barrier(0x0200|0x2000)
            g.read(g.buffers[cg.SAMPLES],0,out.nbytes,out.ctypes.data)
            gpu.texture(10,0)
            gpu.end()
            return out
        finally:
            gpu.tex = original_map


def inputs(n):
    rows = np.zeros((n,4),'u4')
    rows[:,:3] = 42,1,1
    rows.view('f4')[:,3] = .3125
    return rows


def sloped_control(device,r,face):
    # A slope cuts across the closer checker exactly inside column 271.
    # Check all physical samples via the original D32F resolve, including
    # UV discontinuities. The comparison uses the unmodified fourReads.
    gpu = device.gpu
    g = gpu.g
    other = cg.cr.Raster(g,gpu.src,np.tile(face,(6,1,1)),8)
    slopes = np.tile(np.array([1/1024,0],'f4'),(6,1))
    z0 = np.full(6,7/16-271/1024,'f4')
    lamp = SimpleNamespace(slopes=slopes,z0=z0)
    x,y = np.meshgrid(np.arange(264,280),np.arange(16,526))
    q = np.column_stack((x.ravel(),y.ravel(),z0[0]+x.ravel()/1024,y.ravel()%6)).astype('f4')
    v,t,uv,ids,mats = mask.checker()
    try:
        gpu.describe(other,lamp,101)
        mask.draw(other,v,t,uv,ids,mats)
        gpu.publish(other)
        reference = gpu.evaluate(q,4)[:,1]
        # A checker cell can be narrower than the cubic footprint.
        require(0<=reference.min()<.25 and reference.max()==1 and
                ((reference>0)&(reference<1)).any(),
                f'empty sloped comparison {reference.min()}..{reference.max()}')
        gpu.describe(r,lamp,102)
        batch = mask.stage(g,v,t,uv,ids,[(m.alpha,m) for m in mats],encoder=encode)
        mask.issue(r,batch,lambda r,w: device.draw(r,w,False))
        actual = device.evaluate(q)
        require((actual[:,1]==0).all() and np.array_equal(actual[:,0],reference),
                'sample prefill differs from the original sloped-plane filter')
        return len(q)
    finally:
        other.close()


def controls(device):
    from composite_policy import SOLID
    gpu = device.gpu
    g = gpu.g
    face = np.eye(4,dtype='f4')[[3,0,1,2]]
    face[0,3],face[3,3] = 1,9
    lamp = SimpleNamespace(slopes=np.zeros((6,2),'f4'),z0=np.full(6,.125,'f4'))
    r = device.raster(np.tile(face,(6,1,1)))
    try:
        # Solid, single and double sheet, paired cutoff equality, unknown,
        # unknown behind a solid, and a solid behind the receiving plane.
        v,t,ids,mats = [],[],[],[]
        def patch(index,d,mode,alpha=1.):
            start = len(v)
            for x,y in [(0,0),(1,0),(1,1),(0,1)]:
                v.append((((index+x)/4-1)*d,(2*y-1)*d,d))
            t.extend([[start,start+1,start+2],[start,start+2,start+3]])
            ids.extend([len(mats)]*4)
            mats.append((mode,replace(SOLID,base=(1.,1.,1.,alpha))))
        patch(0,2,0)
        patch(1,2,1,.5)
        patch(2,2,1,.5)
        patch(2,3,1,.5)
        patch(3,3,4,.5)
        patch(4,3,4,.25)
        patch(5,2,3)
        patch(6,3,0)
        patch(6,2,3)
        patch(7,6,0)
        q = np.array([[(i+.5)*SIZE/8,193.5,.125,layer] for layer in range(6) for i in range(8)],'f4')
        runs = 0
        for reverse in [False,True]:
            batch = mask.stage(g,np.array(v,'f4'),np.array(t[::-1] if reverse else t,'u4'),
                               np.zeros((len(v),2),'f4'),np.array(ids,'u4'),mats,encoder=encode)
            for product in [True,False]:
                runs += 1
                gpu.describe(r,lamp,runs)
                mask.issue(r,batch,lambda r,w: device.draw(r,w,product))
                result = device.evaluate(q)
                truth = np.tile([0,.5,.25 if product else .5,0,.75,.3125,.3125,1],6)
                require(np.array_equal(result[:,0],truth) and
                        np.array_equal(result[:,1],np.tile([0,0,0,0,0,2,1,0],6)),
                        f'wrong layered shadow {result[:8]}')
        rows = inputs(len(q))
        rows.view('f4')[:,3] = np.linspace(.125,.875,len(q))
        def protected(records,points=q,table=None):
            ans = device.evaluate(points,records,table)
            require((ans[:,1]==-1).all() and np.array_equal(ans[:,0],records.view('f4')[:,3]),
                    'changed a protected receiver')
        for field,value in [(0,43),(1,0),(1,2),(2,0)]:
            copy = rows.copy()
            copy[:,field] = value
            protected(copy)
        bad = q.copy()
        bad[:,2] *= .99
        protected(rows,bad)
        for i,j in [(0,1),(2,1),(2,2),(2,3),(3,0),(3,1),(3,2)]:
            table = gpu.table.copy()
            table[:,i,j] += 1
            protected(rows,table=table)
        gpu.describe(r,lamp,100)
        require(device.valid is not gpu.table,'stale publication')
        return dict(layered=runs*len(q),protected=12*len(q),skipped=True,
                    sloped=sloped_control(device,r,face))
    finally:
        r.close()


if __name__=='__main__':
    src = shaders()
    with cg.Renderer(SIZE,SIZE) as g:
        print(controls(Interval(cg.Coverage(g,src))))
