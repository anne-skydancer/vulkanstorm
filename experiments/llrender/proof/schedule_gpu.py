# SPDX-License-Identifier: GPL-3.0-or-later
"""Standalone GL 4.6 opaque shadow scheduling experiment, one tile per cube face.

The visible working set is dense. Six faces of every light are requested each
tick. Keep a fixed D32F partition, refresh the entire dynamic partition in one
batched draw and compare every result to rebuilding all casters. No viewer data.
"""
import argparse
import ctypes as C
import hashlib
import json
from pathlib import Path
import tempfile
import time

import numpy as np

import body_assets
from page_build import EXT
from room_gpu import (Renderer, U, I, P, FRAMEBUFFER, DEPTH, FLOAT, UINT, ELAPSED, FRAME,
                      PALETTE, MASKS, SAMPLES, INDICES, INSTANCES, COMMANDS, offsets)
from transmission_test import REPO, HERE, build
from vectors import BASIS, SIDE, check

LIGHTS = 12
TILES = 6 * LIGHTS
STATIC, DYNAMIC, DENSE, REPAIR = range(4)
FULL, SKIP, FIRST = (0,TILES), (6,TILES-6), (0,6)
SHAPE = (TILES,SIDE,SIDE)


def shaders():
    scratch = REPO/'.fixture-tmp/m01'
    scratch.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(dir=scratch) as work:
        stages = [('batch',[0,1],'vert',[EXT]), ('opaque',[],'frag',[]),
                  ('receivers',[4,5,7,8,9],'comp',[])]
        return {k:build(Path(work),'schedule_gpu.slang',k,slots,stage,ext)
                for k,slots,stage,ext in stages}


def positions(x,angle):
    actor = body_assets.parts((x,0,0),elbow=angle)
    return np.ascontiguousarray(np.concatenate([p.palette for p in actor])[:,:3])


def count(a):
    return int(np.count_nonzero(a))


class Probe:
    def __init__(self,g,src):
        self.g = g
        fn = g.ctx['fn']
        n = I()
        fn('glGetIntegerv',None,U,P)(0x821D,C.byref(n))
        ext = fn('glGetStringi',C.c_char_p,U,U)
        check(any(ext(0x1F03,i).decode()==EXT for i in range(n.value)), 'requires', EXT)
        self.cast = g.ctx['program']([(0x8B31,src['batch']),(0x8B30,src['opaque'])])
        self.sample = g.ctx['program']([(0x91B9,src['receivers'])])
        self.maps,self.fbo = (U*4)(),(U*4)()
        fn('glCreateTextures',None,U,I,P)(0x8C1A,4,self.maps)
        fn('glCreateFramebuffers',None,I,P)(4,self.fbo)
        for t,fb in zip(self.maps,self.fbo):
            fn('glTextureStorage3D',None,U,I,U,I,I,I)(t,1,0x8CAC,SIDE,SIDE,TILES)
            fn('glNamedFramebufferTexture',None,U,U,U,I)(fb,DEPTH,t,0)
            fn('glNamedFramebufferDrawBuffer',None,U,U)(fb,0)
            fn('glNamedFramebufferReadBuffer',None,U,U)(fb,0)
            check(fn('glCheckNamedFramebufferStatus',U,U,U)(fb,FRAMEBUFFER)==0x8CD5,'shadow fbo')
        self.attach = fn('glBindFramebuffer',None,U,U)
        self.bind = fn('glBindTextureUnit',None,U,U)
        self.clear = fn('glClearTexSubImage',None,U,I,I,I,I,I,I,I,U,U,P)
        self.bind(7,self.maps[STATIC])
        self.bind(8,self.maps[DYNAMIC])
        theta = np.arange(LIGHTS)*2*np.pi/LIGHTS
        lamps = np.column_stack((2*np.cos(theta),2*np.sin(theta),.4+.5*np.cos(3*theta)))
        g._put(FRAME,np.pad(np.vstack((np.reshape(BASIS,(18,3)),lamps)),((0,0),(0,1))).astype('f4'))
        # Eight moving parts. Four lower-LOD stand-ins are stationary casters.
        moving = body_assets.parts()
        parts = list(moving)
        for x,y in [(1.2,.25),(-1.3,-.25),(0,1.3),(0,-1.3)]:
            parts.extend(body_assets.parts((x,y,0),lod=2))
        nv,matrices = g._geometry(parts)
        g._pose(matrices,(0,0,0))
        ni = np.array([len(p.indices) for p in parts])
        base = offsets(np.array([len(p.palette) for p in parts]))
        g._put(INSTANCES,np.column_stack((np.tile(np.arange(TILES),len(parts)),
                                         np.repeat(base,TILES))).astype('u4'))
        g._put(INDICES,np.concatenate([p.indices for p in parts]))
        # Contiguous instance spans also support intentionally missing one
        # complete light and independently drawing only its six repair tiles.
        blocks = []
        self.commands = {}
        m = len(moving)
        for span in (FULL,SKIP,FIRST):
            first,num = span
            for kind,start,end in [('fixed',m,len(parts)),('moving',0,m),('all',0,len(parts))]:
                self.commands[span,kind] = (sum(len(b) for b in blocks)*20,end-start)
                blocks.append(np.column_stack((ni,np.full(len(parts),num),offsets(ni),offsets(nv),
                                               np.arange(len(parts))*TILES+first))[start:end])
        g._put(COMMANDS,np.concatenate(blocks).astype('u4'))
        self.out = np.empty((*SHAPE,4),np.float32)
        g._store(SAMPLES,self.out.nbytes)
        self.palette_bytes = int(base[m])*48
        self.work = dict(lights=LIGHTS,tiles=TILES,tile_side=SIDE,moving_parts=m,
                         moving_triangles=int(ni[:m].sum()//3),fixed_parts=len(parts)-m,
                         fixed_triangles=int(ni[m:].sum()//3),moving_palette_bytes=self.palette_bytes,
                         receivers_per_frame=4*int(np.prod(SHAPE)))
        g._check('shadow setup')

    def upload(self,pose):
        check(pose.nbytes==self.palette_bytes,'changed skeleton')
        self.g.subdata(self.g.buffers[PALETTE],0,pose.nbytes,pose.ctypes.data)

    def draw(self,target,kind,span=FULL):
        # Even when the last actor disappears all previously occupied layers
        # must become clear. Never clear or write the fixed partition again.
        first,num = span
        self.clear(self.maps[target],0,0,0,first,SIDE,SIDE,num,0x1902,FLOAT,None)
        if kind:
            offset,n = self.commands[span,kind]
            self.attach(FRAMEBUFFER,self.fbo[target])
            self.g.use(self.cast)
            self.g.elements(4,UINT,offset,n,0)

    def resolve(self,keys,backup=DENSE):
        self.bind(9,self.maps[backup])
        self.g._put(MASKS,keys)
        self.g.use(self.sample)
        self.g.dispatch(SIDE//8,SIDE//8,TILES)
        self.g.barrier(0x0200|0x2000)

    def read(self):
        self.g.read(self.g.buffers[SAMPLES],0,self.out.nbytes,self.out.ctypes.data)
        self.g._check('shadow receiver readback')
        return self.out

    def depth(self,target):
        a = np.empty(SHAPE,'f4')
        self.g.texture_read(self.maps[target],0,0x1902,FLOAT,a.nbytes,a.ctypes.data)
        self.g._check('shadow depth readback')
        check(np.all((a>=0)&(a<=1)),'invalid depth')
        return a


def revisions(current,dense=False):
    return np.tile(np.array([current,0 if dense else current,current if dense else 0],'u4'),(TILES,1))


def blocked(z):
    d = np.array([1.,2.,4.,8.],np.float32)
    return z[...,None] > (.05*(16-d)/(16-.05))/d


def verify(result,depth,source):
    check(np.array_equal(result[...,0].view('u4'),depth.view('u4')),'depth mismatch')
    bits = blocked(depth) @ np.array([1,2,4,8],'u1')
    check(np.array_equal(result[...,1],bits) and np.all(result[...,2]==source),'visibility mismatch')


def correctness(p,poses):
    p.draw(STATIC,'fixed')
    fixed = p.depth(STATIC)
    check(count(fixed)>0,'empty fixed scene')
    prev = fixed
    results = {}
    for revision,(name,pose) in enumerate(zip(['enter','bend','move','remove'],[*poses,None]),1):
        if pose is not None:
            p.upload(pose)
        p.draw(DENSE,'all' if pose is not None else 'fixed')
        reference = p.depth(DENSE)
        p.resolve(revisions(revision,dense=True))
        verify(p.read(),reference,2)
        old,new = blocked(prev),blocked(reference)
        prior,added = count(old & ~new),count(new & ~old)
        check(prior+added>0 and (name!='move' or min(prior,added)>0),'insufficient motion',name)
        if name=='move':
            # Leave stale depth in the first six layers. Block publication
            # until a dedicated dense draw of exactly these layers finishes.
            p.draw(DYNAMIC,'moving',SKIP)
            stale = np.maximum(fixed,p.depth(DYNAMIC))
            failures = count(blocked(stale)!=new)
            check(failures>0 and np.array_equal(stale[6:],reference[6:]),'fault inactive')
            keys = revisions(revision)
            keys[:6,1:] = revision-1
            p.resolve(keys,REPAIR)
            check(np.all(p.read()[:6,:, :,2]==0),'missing work consumed')
            verify(p.out[6:],reference[6:],1)
            p.draw(REPAIR,'all',FIRST)
            keys[:6,2] = revision
            p.resolve(keys,REPAIR)
            verify(p.read(),reference,np.where(np.arange(TILES)[:,None,None]<6,2,1))
            recovery = dict(unserved_tiles_rejected=6,stale_receiver_errors=failures,
                            repaired_tiles=6,repaired_errors=0)
        p.draw(DYNAMIC,'moving' if pose is not None else None)
        p.resolve(revisions(revision))
        verify(p.read(),reference,1)
        if name=='remove':
            check(count(p.depth(DYNAMIC))==0 and np.array_equal(reference,fixed),'ghost on removal')
        results[name] = dict(stale_false_shadows=prior,stale_light_leaks=added,
                             overlay_depth_errors=0,overlay_receiver_errors=0)
        prev = reference
    p.g._check('shadow correctness')
    return dict(frames=results,missing=recovery,static_nonzero_texels=count(fixed),
                static_sha256=hashlib.sha256(fixed).hexdigest())


def bench(p,poses,warmup=4,runs=20):
    # Alternate order within pairs. Collect timer results outside both
    # measured regions. Hardware timings include commands and lookup only.
    g = p.g
    ids = (U*(2*(warmup+runs)))()
    g.ctx['fn']('glGenQueries',None,I,P)(len(ids),ids)
    queued = []
    for i in range(warmup+runs):
        for dense in (i%2==0,i%2!=0):
            keys = revisions(1+i,dense)
            pose = poses[i%2]
            query = ids[len(queued)]
            g.begin(ELAPSED,query)
            start = time.perf_counter_ns()
            p.upload(pose)
            if dense:
                p.draw(DENSE,'all')
            else:
                p.draw(DYNAMIC,'moving')
            p.resolve(keys)
            cpu = time.perf_counter_ns()-start
            g.end(ELAPSED)
            queued.append((query,'dense' if dense else 'overlay',cpu))
    times = {'dense':[],'overlay':[]}
    for query,key,cpu in queued[2*warmup:]:
        gpu = C.c_uint64()
        g.timer(query,0x8866,C.byref(gpu))
        check(gpu.value>0,'empty GPU query')
        times[key].append((cpu,gpu.value))
    g._check('shadow timing')
    result = dict(warmup_pairs=warmup,measured_pairs=runs,
                  scope='One palette upload, one full-array clear, one MDI and exhaustive receiver dispatch per path. Excludes pose generation, initial static build and readback.')
    for key,samples in times.items():
        stats = np.percentile(np.array(samples)/1e6,[50,95],axis=0).round(5)
        result[key] = dict(cpu_submit_ms_p50_p95=stats[:,0].tolist(),gpu_ms_p50_p95=stats[:,1].tolist())
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    src = shaders()
    poses = [positions(-.6,0),positions(-.6,1.15),positions(.7,-.85)]
    with Renderer(SIDE,SIDE) as g:
        p = Probe(g,src)
        tests = correctness(p,poses)
        timings = bench(p,poses[1:])
        check(hashlib.sha256(p.depth(STATIC)).hexdigest()==tests['static_sha256'],'fixed cache changed')
        report = dict(spdx='GPL-3.0-or-later',device=g.info['device'],gl=g.info['gl'],requires=EXT,
                      glsl_sha256={k:hashlib.sha256(v.encode()).hexdigest() for k,v in src.items()},
                      scope='Opaque D32F only. Packaged classic avatar and four frozen LOD2 bodies. Fixed synthetic point lights. All six root faces per light. No page culling, alpha, filtering, viewer or frame-rate claim.',
                      work=p.work,correctness=tests,timing=timings)
    output = json.dumps(report,indent=2)+'\n'
    if args.record:
        (HERE.parent/'evidence/schedule-gpu.json').write_text(output,encoding='utf-8')
    print(output,end='')


if __name__=='__main__':
    main()
