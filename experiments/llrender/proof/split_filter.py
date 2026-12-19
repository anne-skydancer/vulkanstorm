# SPDX-License-Identifier: GPL-3.0-or-later
"""GL 4.6 raster-only test of fixed root reuse, current pose and cubic comparison filtering."""
import ctypes as C
from pathlib import Path
import tempfile

import triangle_replay as tr
import triangle_repetition as rpt
import numpy as np
from replay import require
from room_gpu import (Renderer, PALETTE, MATERIAL, SAMPLES, VERTICES, INDICES,
                      COMMANDS, DISCARD, FRAMEBUFFER, U, I, P, FLOAT, UINT, ELAPSED)

SIDE = rpt.SIDE
TARGET = 0x8C1A  # TEXTURE_2D_ARRAY
FILTERS = ('linearOnly','cubicOnly')


def shaders():
    src = tr.shaders()
    with tempfile.TemporaryDirectory(dir=tr.REPO/'.fixture-tmp/m01') as tmp:
        name = 'split_shadow.slang'
        src['cast'] = tr.build(Path(tmp),name,'cast',[0],'vert',[tr.EXT])
        for entry in ('shade',*FILTERS):
            src[entry] = tr.build(Path(tmp),name,entry,[1,2,5,6],'vert',first_zero=True)
        src['receiverID'] = tr.build(Path(tmp),name,'receiverID',[],'frag')
        src['shadePlane'] = tr.build(Path(tmp),name,'shadePlane',[1,2,3,5,7],'vert',
                                     first_zero=True,spirv_capability='spvImageGatherExtended')
        require(src['shadePlane'].count('textureGather(')==4,'unexpected gather lowering')
        for entry,count in zip(FILTERS,(1,4)):
            require(src[entry].count('compareAt_0(')==count+1,'unexpected hardware filter count')
    return src


def pages(n,pose=1):
    rows = np.zeros((n,4,4),'u4')
    ids = np.arange(n)
    rows[:,0] = np.column_stack((ids,ids+100,ids+3,ids+5))
    rows[:,1] = rows[:,0]
    rows[:,2] = np.column_stack((ids,np.tile([pose,n,n],(n,1))))
    rows[:,3,:3] = rows[:,0,1:]
    rows[:,3,3] = pose
    return rows


class Filter:
    def __init__(self,g,src):
        self.g = g
        fn = g.ctx['fn']
        self.program = {k:g.ctx['program']([(0x8B31,src[k])]) for k in ('shade','shadePlane',*FILTERS)}
        self.draw = fn('glDrawArrays',None,U,I,I)
        self.bind = fn('glBindFramebuffer',None,U,U)
        self.texture = fn('glBindTextureUnit',None,U,U)
        self.parameter = fn('glTextureParameteri',None,U,U,I)
        self.vao = U()
        fn('glCreateVertexArrays',None,I,P)(1,C.byref(self.vao))
        self.select = fn('glBindVertexArray',None,U)
        self.queries = fn('glGenQueries',None,I,P)

    def evaluate(self,gl,table,points,*,timing=None,slopes=None):
        g = self.g
        self.bind(FRAMEBUFFER,0)
        self.select(self.vao)
        plane = slopes is not None
        if plane:
            require(slopes.shape==(len(points),2) and slopes.dtype==np.float32,'bad slopes')
            g._put(3,slopes)
        unit = 7 if plane else 6
        for setting,value in [(0x2801,0x2601),(0x2800,0x2601),  # MIN/MAG LINEAR
                              (0x884C,0 if plane else 0x884E),(0x884D,0x0206)]:  # COMPARE_REF, GEQUAL
            self.parameter(gl.tex,setting,value)
        self.texture(unit,gl.tex)
        values = np.empty((len(points),2),'f4')
        g._put(PALETTE,table)
        g._put(MATERIAL,points)
        g._store(SAMPLES,values.nbytes)
        g.enable(DISCARD)
        g.use(self.program['shadePlane' if plane else 'shade'])
        self.draw(0,0,len(points))
        def read():
            dst = np.empty_like(values)
            g.barrier(0x0200)
            g.read(g.buffers[SAMPLES],0,dst.nbytes,dst.ctypes.data)
            return dst
        values = read()
        if timing is not None:
            # One identical stream for both methods. Check single-mode
            # output independently before collecting interleaved timer data.
            modes = ('shadePlane',) if plane else FILTERS
            for j,name in enumerate(modes):
                g.use(self.program[name])
                self.draw(0,0,len(points))
                require(np.array_equal(values[:,j],read()[:,j]),'variant diverged')
            ids = (U*(len(modes)*(rpt.WARM+rpt.RUNS)))()
            self.queries(len(ids),ids)
            queue = []
            for i in range(rpt.WARM+rpt.RUNS):
                for name in modes[::1-2*(i%2)]:
                    q = ids[len(queue)]
                    g.use(self.program[name])
                    g.begin(ELAPSED,q)
                    self.draw(0,0,len(points))
                    g.end(ELAPSED)
                    # WAW ordering outside the measured draw.
                    g.barrier(0x2000)
                    queue.append((name,q))
            for name,q in queue[len(modes)*rpt.WARM:]:
                timing[name].append(rpt.query_value(g,q)*1e6/len(points))
        g.disable(DISCARD)
        self.texture(unit,0)
        self.select(g.vao)
        self.bind(FRAMEBUFFER,gl.fb)
        g.use(gl.cast)
        g._check('filtered visibility')
        return values


def oracle(z,points):
    # Independent double-precision discrete convolution, no paired taps.
    x,y,d = points[:,:3].astype(float).T
    ix,iy = np.floor(x).astype(int),np.floor(y).astype(int)
    out = np.zeros((len(x),2))
    def weights(t):
        a = abs(t)
        return np.maximum(1-a,0),np.where(a<1,(4-6*a*a+3*a**3)/6,(2-a)**3/6)
    for dx in (-1,0,1,2):
        a,b = weights(x-ix-dx)
        for dy in (-1,0,1,2):
            c,e = weights(y-iy-dy)
            lit = d>=z[iy+dy,ix+dx]
            out[:,0] += a*c*lit
            out[:,1] += b*e*lit
    return out


def controls(g,src,filt):
    # Two actual, overlapping light-space layers. Layer zero is immutable.
    # Layer one is restored on every pose, including the empty pose.
    face = np.eye(4,dtype='f4')[[3,0,1,2]]
    face[0,3],face[3,3] = 1,9
    gl = tr.Replay(g,src,np.stack((face,face)),side=SIDE)
    def quad(lo,hi,d):
        return [(x*d,y*d,d) for x,y in [(lo,-1),(hi,-1),(hi,1),(lo,1)]]
    verts = quad(-1,0,3)+quad(0,1,2)+quad(-.5,.5,2)
    g._put(VERTICES,np.array(verts,'f4'))
    g._put(INDICES,np.array([0,1,2,0,2,3],'u4'))
    g._put(COMMANDS,np.array([[6,1,0,0,0],[6,1,0,4,1],[6,1,0,8,1]],'u4'))
    g.use(gl.cast)
    copy = g.ctx['fn']('glCopyImageSubData',None,U,U,I,I,I,I,U,U,I,I,I,I,I,I,I)
    def read():
        arr = np.empty((2,SIDE,SIDE),'f4')
        g.texture_read(gl.tex,0,0x1902,FLOAT,arr.nbytes,arr.ctypes.data)
        return arr
    fixed = gl.depth((0,1))[0]
    require(np.all(fixed[:,:272]>0) and not fixed[:,272:].any(),'static coverage')
    table = pages(1)
    table[0,2] = [1,1,1,2]
    rng = np.random.default_rng(42)
    queries = np.zeros((4096,4),'f4')
    queries[:,:2] = rng.uniform(15.5,527.5,(4096,2))
    queries[:,0] = rng.choice([136,272,408],4096)+rng.uniform(-2.5,1.5,4096)
    queries[:,2] = rng.choice([0,.1,.3,.5,1],4096)
    queries[:4,:3] = [[271.5,200,.1],[15.5,15.5,.1],[527.5,527.5,.1],[271.5,200,.3]]
    error = np.zeros(2)
    # Republish the changing pose only. Validate every depth and filter
    # pattern against an independent reconstruction.
    for pose in range(1,101):
        copy(gl.tex,TARGET,0,0,0,0,gl.tex,TARGET,0,0,0,1,SIDE,SIDE,1)
        if pose%3:
            g.elements(4,UINT,20*(pose%3),1,0)
        table[0,2,1] = table[0,3,3] = pose
        depth = read()
        require(np.array_equal(depth[0],fixed),'fixed depth mutated')
        expected = fixed.copy()
        if pose%3:
            left,right = (272,544) if pose%3==1 else (136,408)
            expected[:,left:right] = 7/16
        require(np.array_equal(depth[1],expected),'failed composite restore')
        v = filt.evaluate(gl,table,queries)
        require(0<=v.min()<=v.max()<=1,'visibility out of bounds')
        if pose<=3:
            error = np.maximum(error,abs(v-oracle(expected,queries)).max(0))
        if pose%3==1:
            require(v[0].max()==0 and np.allclose(v[3],.5,atol=.005),'opposite blockers leaked')
        if pose%3==0:
            require(np.allclose(v[0],.5,atol=.005) and v[2].min()==1,'ghost caster')
    # The fixture will not interpret a failed lookup as lit or shadowed.
    faults = [(0,i) for i in range(4)]+[(1,i) for i in range(4)]+[(2,i) for i in (0,1)]+[(3,i) for i in range(4)]
    broken = np.repeat(table,len(faults),axis=0)
    for row,(a,b) in zip(broken,faults):
        row[a,b] += 1
    probes = queries[:len(faults)].copy()
    probes[:,3] = np.arange(len(faults))
    require((filt.evaluate(gl,broken,probes)==-1).all(),'accepted stale/missing page')
    require(error.max()<.008,f'comparison filtering error {error}')
    return dict(static_builds=1,updates=pose,depth_values=pose*depth.size,
                rejected_faults=len(faults),maximum_absolute_filter_error=error.tolist())


def edge_test(g,src,filt):
    # A shallow diagonal, one texel of horizontal change per four rows.
    # Compare along the true edge and across it, independently of any mesh.
    face = np.eye(4,dtype='f4')[[3,0,1,2]]
    face[0,3],face[3,3] = 1,9
    gl = tr.Replay(g,src,face[None],side=SIDE)
    g._put(VERTICES,np.array([[-2,-2,2],[-.5,-2,2],[.5,2,2],[-2,2,2]],'f4'))
    g._put(INDICES,np.array([0,1,2,0,2,3],'u4'))
    g._put(COMMANDS,np.array([[6,1,0,0,0]],'u4'))
    g.use(gl.cast)
    depth = gl.depth((0,1))[0]
    px = np.arange(SIDE)-271.5
    require(np.array_equal(depth>0,px[None,:]<.25*px[:,None]),'diagonal coverage')
    offset = np.linspace(-2,2,257)
    y = np.arange(144,400,1/8)
    x = 271.5+.25*(y-271.5)
    q = np.zeros((len(y),len(offset),4),'f4')
    q[:,:,0] = x[:,None]+offset
    q[:,:,1] = y[:,None]
    q[:,:,2] = .1
    values = filt.evaluate(gl,pages(1),q.reshape(-1,4)).reshape(*q.shape[:2],2)
    exact = oracle(depth,q.reshape(-1,4)).reshape(values.shape)
    rows = {}
    for j,key in enumerate(('linear','cubic')):
        curves = values[:,:,j]
        # Quantization of the hardware linear weights can produce small
        # reversals in nearly flat tails. Check every value against the
        # discrete convolution and require unique threshold crossings.
        error = float(abs(curves-exact[:,:,j]).max())
        require(error<.008 and curves[:,0].max()==0 and curves[:,-1].min()==1,'filter shape')
        def cross(t):
            high = curves>=t
            require(not (high[:,:-1]&~high[:,1:]).any(),'multiple crossings')
            k = high.argmax(1)
            i = np.arange(len(y))
            frac = (t-curves[i,k-1])/(curves[i,k]-curves[i,k-1])
            return offset[k-1]+frac*(offset[k]-offset[k-1])
        left,mid,right = map(cross,(.1,.5,.9))
        rows[key] = dict(contour_rms_texels=float(np.sqrt((mid**2).mean())),
                         max_filter_error=error,largest_backstep=float(-np.diff(curves,axis=1).min()),
                         edge_ripple_pp=float(np.ptp(curves[:,128])*100),
                         mean_width_10_90_texels=float((right-left).mean()))
    require(rows['cubic']['edge_ripple_pp']<rows['linear']['edge_ripple_pp'],'edge modulation')
    return rows


if __name__=='__main__':
    program = shaders()
    with Renderer(SIDE,SIDE) as gpu:
        filt = Filter(gpu,program)
        print(controls(gpu,program,filt))
        print(edge_test(gpu,program,filt))
