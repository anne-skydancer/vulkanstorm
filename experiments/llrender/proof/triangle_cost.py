# SPDX-License-Identifier: GPL-3.0-or-later
"""Controlled opaque caster tessellation sweep for schedule_gpu.

Every density covers the same 72 root tiles once. All mesh streams are
resident, commands share one MDI buffer and the camera and lights stay put.
Only the index count and mesh offsets vary. This measures the combined
geometry cost, including fetch, skinning, assembly and rasterization.
"""
import argparse
import ctypes as C
import hashlib
import json
import time

import numpy as np

from room import VERTEX
from room_gpu import (Renderer, U, I, P, B, FRAMEBUFFER, DEPTH, FLOAT, UINT, ELAPSED,
                      FRAME, INSTANCES, VERTICES, INDICES, COMMANDS)
from schedule_gpu import shaders, EXT, TILES, LIGHTS, SIDE, SHAPE, BASIS, HERE
from vectors import check


GRIDS = (1,8,16,32,45,64,128,256)
TEXELS = TILES*SIDE*SIDE
SAMPLES_PASSED,PRIMITIVES_GENERATED = 0x8914,0x8C87
CULL_FACE = 0x0B44


def streams():
    """One indexed CCW grid per density, two triangles per cell."""
    meshes,indices,commands = [],[],[]
    nv = ni = 0
    for cells in GRIDS:
        stride = cells+1
        axis = np.linspace(-1,1,stride,dtype=np.float32)
        xy = np.stack(np.meshgrid(axis,axis),axis=-1).reshape(-1,2)
        vertices = np.zeros(len(xy),dtype=VERTEX)
        vertices['position'][:,:2] = xy
        vertices['weights'][:,0] = 1
        vertices['normal'][:,2] = 1
        a = np.arange(len(xy),dtype=np.uint32).reshape(stride,stride)[:-1,:-1].ravel()
        b,c,d = a+1,a+stride,a+stride+1
        faces = np.column_stack((a,b,d,a,d,c)).reshape(-1,3)
        p,q,r = xy[faces].transpose(1,0,2).astype(np.float64)
        area2 = (q[:,0]-p[:,0])*(r[:,1]-p[:,1])-(q[:,1]-p[:,1])*(r[:,0]-p[:,0])
        check(len(faces)==2*cells*cells and np.all(area2>0) and abs(area2.sum()-8)<1e-10,
              'invalid tessellation',cells)
        commands.append((faces.size,TILES,ni,nv,0))
        meshes.append(vertices)
        indices.append(faces.ravel())
        nv += len(vertices)
        ni += faces.size
    return np.concatenate(meshes),np.concatenate(indices),np.array(commands,'u4')


def scene():
    # A separate fronto-parallel square for each root face. Integer centres
    # and power-of-two distances keep depth constant inside each square.
    axes = np.array(BASIS,'f4')
    lamps = np.zeros((LIGHTS,3),'f4')
    lamps[:,0] = 16*np.arange(LIGHTS)
    frame = np.pad(np.vstack((axes.reshape(-1,3),lamps)),((0,0),(0,1)))
    layers = np.arange(TILES,dtype='u4')
    instances = np.column_stack((layers,layers))
    forward,right,up = axes[layers%6].transpose(1,0,2)
    distance = np.exp2(layers%4).astype('f4')
    poses = np.stack((right,up,forward,forward),axis=2)*distance[:,None,None]
    poses[:,:,3] += lamps[layers//6]
    expected = (.05*(16-distance)/(16-.05))/distance
    return frame,instances,poses,expected


class Sweep:
    def __init__(self,g,src,geometry):
        self.g = g
        fn = g.ctx['fn']
        n = I()
        fn('glGetIntegerv',None,U,P)(0x821D,C.byref(n))
        ext = fn('glGetStringi',C.c_char_p,U,U)
        check(any(ext(0x1F03,i).decode()==EXT for i in range(n.value)),'requires',EXT)
        self.cast = g.ctx['program']([(0x8B31,src['batch']),(0x8B30,src['opaque'])])
        self.tex,self.fb = U(),U()
        fn('glCreateTextures',None,U,I,P)(0x8C1A,1,C.byref(self.tex))
        fn('glTextureStorage3D',None,U,I,U,I,I,I)(self.tex,1,0x8CAC,SIDE,SIDE,TILES)
        fn('glCreateFramebuffers',None,I,P)(1,C.byref(self.fb))
        fn('glNamedFramebufferTexture',None,U,U,U,I)(self.fb,DEPTH,self.tex,0)
        fn('glNamedFramebufferDrawBuffer',None,U,U)(self.fb,0)
        fn('glNamedFramebufferReadBuffer',None,U,U)(self.fb,0)
        check(fn('glCheckNamedFramebufferStatus',U,U,U)(self.fb,FRAMEBUFFER)==0x8CD5,'shadow fbo')
        self.attach = fn('glBindFramebuffer',None,U,U)
        self.clear = fn('glClearTexSubImage',None,U,I,I,I,I,I,I,I,U,U,P)
        self.queries = fn('glGenQueries',None,I,P)
        g.disable(CULL_FACE)
        check(not fn('glIsEnabled',B,U)(CULL_FACE),'backface culling active')
        frame,instances,poses,self.expected = scene()
        g._put(FRAME,frame)
        g._put(INSTANCES,instances)
        g._pose(poses,(0,0,0))
        for slot,stream in zip((VERTICES,INDICES,COMMANDS),geometry):
            g._put(slot,stream)
        self.stride = geometry[-1].strides[0]
        g._check('triangle sweep setup')

    def draw(self,offset):
        self.clear(self.tex,0,0,0,0,SIDE,SIDE,TILES,0x1902,FLOAT,None)
        self.attach(FRAMEBUFFER,self.fb)
        self.g.use(self.cast)
        self.g.elements(4,UINT,offset,1,0)

    def result(self,query):
        value = C.c_uint64()
        self.g.timer(query,0x8866,C.byref(value))
        return value.value

    def verify(self):
        # No sample counting, readbacks or statistics queries in timed runs.
        rows = []
        ids = (U*2)()
        self.queries(2,ids)
        for i,cells in enumerate(GRIDS):
            self.g.begin(PRIMITIVES_GENERATED,ids[0])
            self.g.begin(SAMPLES_PASSED,ids[1])
            self.draw(i*self.stride)
            self.g.end(SAMPLES_PASSED)
            self.g.end(PRIMITIVES_GENERATED)
            triangles,samples = map(self.result,ids)
            check(triangles==2*cells*cells*TILES,'primitive count',cells,triangles)
            check(samples==TEXELS,'coverage',cells,samples)
            z = np.empty(SHAPE,'f4')
            self.g.texture_read(self.tex,0,0x1902,FLOAT,z.nbytes,z.ctypes.data)
            check(np.allclose(z,self.expected[:,None,None],rtol=2e-7,atol=0),'unexpected depth',cells)
            digest = hashlib.sha256(z).hexdigest()
            check(not rows or digest==rows[0]['depth_sha256'],'depth differs',cells)
            rows.append(dict(grid_side=cells,triangles=triangles,triangles_per_texel=triangles/TEXELS,
                             samples_passed=samples,depth_sha256=digest))
        self.g._check('coverage and depth')
        return rows


WARMUP,RUNS,REPEAT = 8,48,3


def bench(probe,rows):
    # Rotate and reverse so each mesh appears equally often in each position.
    # Read the timer queries only after issuing a complete block of sweeps.
    g = probe.g
    n = len(rows)
    ids = (U*(n*n))()
    probe.queries(len(ids),ids)
    times = [[] for _ in rows]
    for base in range(-WARMUP,RUNS,n):
        pending = []
        order = list(range(n))
        if base//n%2:
            order.reverse()
        for shift in range(n):
            for i in order[shift:]+order[:shift]:
                query = ids[len(pending)]
                offset = i*probe.stride
                g.begin(ELAPSED,query)
                start = time.perf_counter_ns()
                for _ in range(REPEAT):
                    probe.draw(offset)
                elapsed = time.perf_counter_ns()-start
                g.end(ELAPSED)
                pending.append((i,query,elapsed))
        for i,query,cpu in pending:
            gpu = probe.result(query)
            check(gpu>0,'empty GPU query')
            if base>=0:
                times[i].append((cpu,gpu))
    g._check('triangle timing')
    for row,pairs in zip(rows,times):
        check(len(pairs)==RUNS,'incomplete sample set')
        stats = np.percentile(np.array(pairs)/(REPEAT*1e6),[50,95],axis=0).round(6)
        row.update(cpu_submit_ms_p50_p95=stats[:,0].tolist(),gpu_ms_p50_p95=stats[:,1].tolist())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--record',action='store_true')
    mode.add_argument('--check',action='store_true',help='validate CPU data and Slang output without GL')
    args = parser.parse_args()
    src = shaders()
    geometry = streams()
    if args.check:
        frame,instances,poses,expected = scene()
        check(frame.shape==(18+LIGHTS,4) and poses.shape==(TILES,3,4) and
              instances.shape==(TILES,2) and np.all(expected>0),'invalid synthetic scene')
        print('Mesh, transform and offline shader checks passed. No GL context opened.')
        return
    with Renderer(SIDE,SIDE) as g:
        probe = Sweep(g,src,geometry)
        rows = probe.verify()
        bench(probe,rows)
        report = dict(spdx='GPL-3.0-or-later',device=g.info['device'],gl=g.info['gl'],requires=EXT,
                      glsl_sha256={k:hashlib.sha256(src[k].encode()).hexdigest() for k in ('batch','opaque')},
                      lights=LIGHTS,tiles=TILES,tile_side=SIDE,texels=TEXELS,backface_culling=False,
                      mdi_calls=1,commands=1,instances=TILES,warmups=WARMUP,samples=RUNS,
                      draws_per_sample=REPEAT,
                      scope='Per clear and one batched opaque D32F draw. Same fixed view, transforms and schedule_gpu shader. Resident indexed grids vary in tessellation. CPU values measure Python submission. Excludes upload, receiver lookup, readback and viewer rendering.',
                      results=rows)
    output = json.dumps(report,indent=2)+'\n'
    if args.record:
        (HERE.parent/'evidence/triangle-cost.json').write_text(output,encoding='utf-8')
    print(output,end='')


if __name__=='__main__':
    main()
