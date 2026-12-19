# SPDX-License-Identifier: GPL-3.0-or-later
"""One private, pre-skinned M1GM pose. Compare dense and culled opaque work.

Use the same lamp admission, face interiors and subset as schedule_triangles.
No viewer hooks, texture data, object names, coordinates or images are exported.
"""
import argparse
from collections import Counter
import ctypes as C
import hashlib
import json
from pathlib import Path
import tempfile
import time

import schedule_triangles as st  # set single-thread BLAS before importing NumPy
import numpy as np

from page_build import EXT
from room_gpu import (Renderer, U, I, P, S, FRAMEBUFFER, DEPTH, FLOAT, UINT, ELAPSED,
                      FRAME, INSTANCES, VERTICES, INDICES, COMMANDS, SAMPLES, DISCARD, SERIAL)
from transmission_test import REPO, HERE, build
from vectors import check


SIDE,CLUSTER = 256,128
WARMUP,RUNS = 8,40
TARGET = HERE.parent/'evidence/triangle-replay.json'


def shaders():
    scratch = REPO/'.fixture-tmp/m01'
    scratch.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(dir=scratch) as work:
        return dict(cast=build(Path(work),'triangle_replay.slang','cast',[0],'vert',[EXT]),
                    inspect=build(Path(work),'triangle_replay.slang','inspect',[0,5],'vert'),
                    solid=build(Path(work),'triangle_replay.slang','solid',[],'frag'))


def recover(folder,tick,*,on_part=None):
    sample = next((s for s in st.assignments(folder) if s[0]==tick),None)
    check(sample is not None,'missing replay sample')
    _,key,bounds,views = sample
    xyz,indices,nonzero,coverage,digest = st.geometry(folder,tick,key,bounds,on_part=on_part)
    check(coverage['complete_linked_geometry'] and len(views)>0,'incomplete sample')
    check(len(indices)-np.count_nonzero(nonzero)==coverage['zero_base_alpha'],'alpha accounting')
    # Rebase the recovered positions and projection centres together in double
    # precision. Both paths use the same float32 buffers from here on.
    origin = (np.array(bounds[:3])+bounds[3:])*.5
    faces = np.zeros((len(views),4,4),'f4')
    for face,view in zip(faces,views):
        face[0,:3] = view.origin-origin
        face[1:,:3] = view.axes
        face[0,3],face[3,3] = view.near,view.far
    check(coverage['body']>0 and coverage['rigged']>0 and coverage['rigid']>0 and
          coverage['body']+coverage['rigged']+coverage['rigid']==len(indices),'caster census')
    # room.read_mesh assigns every classic body part base alpha one. The
    # nonzero subset therefore keeps the entire body as well as attachments.
    vertices = np.ascontiguousarray(xyz-origin,dtype='f4')
    check(np.isfinite(vertices).all() and np.isfinite(faces).all() and
          np.all(faces[:,0,3]>0) and np.all(faces[:,0,3]<faces[:,3,3]),'bad input')
    ids = np.linspace(0,len(vertices)-1,512,dtype=int)
    reference = []
    for view in views:
        x,y,d = view.axes @ (xyz[ids]-view.origin).T
        z = view.near*(view.far-d)/(view.far-view.near)
        reference.append(np.stack((x,y,z,d),axis=1))
    meta = dict(tick=tick,geometry_sha256=digest,faces=len(views),families=Counter(v.family for v in views),
                recovered=coverage,side=SIDE)
    return vertices,indices,nonzero,faces,vertices[ids],np.array(reference),meta


def prepare(vertices,triangles,faces):
    # Consecutive index ranges keep the original triangle order. Test each
    # cluster AABB against the six clip planes of each face. Retain anything
    # straddling a plane, including triangles smaller than a texel.
    first = np.arange(0,len(triangles),CLUSTER)
    points = vertices[triangles.ravel()]
    lo = np.minimum.reduceat(points,3*first,axis=0).astype(float)
    hi = np.maximum.reduceat(points,3*first,axis=0).astype(float)
    centre,half = (lo+hi)*.5,(hi-lo)*.5
    origin,x,y,z = faces.astype(float).transpose(1,0,2)
    normals = np.stack((z,-z,z+x,z-x,z+y,z-y),axis=1)[:,:,:3]
    offsets = -np.einsum('ijk,ik->ij',normals,origin[:,:3])
    offsets[:,0] -= origin[:,3]
    offsets[:,1] += z[:,3]
    # Pad using the absolute magnitudes before subtraction or dot products.
    # This admits extra clusters near a plane to cover float32 roundoff.
    reach = np.max(abs(centre)+half,axis=0)+abs(origin[:,:3])
    scale = ((abs(x[:,:3])+abs(y[:,:3])+abs(z[:,:3]))*reach).sum(1)+z[:,3]
    guard = 64*np.finfo('f4').eps*np.maximum(scale,1)
    planes = normals.reshape(-1,3)
    support = planes @ centre.T + abs(planes) @ half.T + offsets.reshape(-1,1)
    keep = (support.reshape(len(faces),6,-1)>=-guard[:,None,None]).all(axis=1)
    return commands(keep,len(triangles)),keep


def commands(keep,n):
    first = np.arange(0,n,CLUSTER)
    # Merge adjacent accepted ranges per face. Each command points into
    # resident indices, and baseInstance chooses the face's D32F layer.
    edges = np.diff(np.pad(keep.astype('i1'),((0,0),(1,1))),axis=1)
    layer,begin = np.nonzero(edges==1)
    end_layer,end = np.nonzero(edges==-1)
    check(len(begin)>0 and np.array_equal(layer,end_layer),'invalid cluster ranges')
    limits = np.append(first,n)*3
    cmd = np.column_stack((limits[end]-limits[begin],np.ones_like(layer),limits[begin],
                           np.zeros_like(layer),layer)).astype('u4')
    return cmd


def audit(vertices,triangles,faces,cmd,keep):
    # Independent check on individual vertices. Every rejected cluster must
    # fail a common plane. No per-triangle coverage estimate is used to cull.
    starts = np.arange(0,triangles.size,3*CLUSTER)
    for i,face in enumerate(faces):
        x,y,z = face[1:,:3] @ (vertices-face[0,:3]).T
        code = ((z<face[0,3]).astype('u1') | ((z>face[3,3]).astype('u1')<<1) |
                ((x < -z).astype('u1')<<2) | ((x>z).astype('u1')<<3) |
                ((y < -z).astype('u1')<<4) | ((y>z).astype('u1')<<5))
        common = np.bitwise_and.reduceat(code[triangles.ravel()],starts)
        check(np.all(common[~keep[i]]!=0),'rejected crossing cluster',i)
        spans = cmd[cmd[:,4]==i]
        starts_kept = spans[:,2]//(3*CLUSTER)
        ends_kept = (spans[:,2]+spans[:,0]+3*CLUSTER-1)//(3*CLUSTER)
        delta = np.zeros(len(starts)+1,int)
        delta[starts_kept] += 1
        delta[ends_kept] -= 1
        check(np.array_equal(np.cumsum(delta)[:-1],keep[i]),'incorrect command coverage')
    check(0<int(cmd[:,0].sum())<triangles.size*len(faces),'no culling')


def stats(ns):
    return np.percentile(np.array(ns)/1e6,[50,95],axis=0).round(6)


class Replay:
    def __init__(self,g,src,faces,*,side=SIDE):
        self.g = g
        self.side = side
        self.n = len(faces)
        fn = g.ctx['fn']
        n = I()
        fn('glGetIntegerv',None,U,P)(0x821D,C.byref(n))
        ext = fn('glGetStringi',C.c_char_p,U,U)
        check(any(ext(0x1F03,i).decode()==EXT for i in range(n.value)),'requires',EXT)
        self.cast = g.ctx['program']([(0x8B31,src['cast']),(0x8B30,src['solid'])])
        self.inspect = g.ctx['program']([(0x8B31,src['inspect'])])
        self.tex,self.fb = U(),U()
        fn('glCreateTextures',None,U,I,P)(0x8C1A,1,C.byref(self.tex))
        fn('glTextureStorage3D',None,U,I,U,I,I,I)(self.tex,1,0x8CAC,side,side,self.n)
        fn('glCreateFramebuffers',None,I,P)(1,C.byref(self.fb))
        fn('glNamedFramebufferTexture',None,U,U,U,I)(self.fb,DEPTH,self.tex,0)
        fn('glNamedFramebufferDrawBuffer',None,U,U)(self.fb,0)
        fn('glNamedFramebufferReadBuffer',None,U,U)(self.fb,0)
        check(fn('glCheckNamedFramebufferStatus',U,U,U)(self.fb,FRAMEBUFFER)==0x8CD5,'shadow fbo')
        fn('glBindFramebuffer',None,U,U)(FRAMEBUFFER,self.fb)
        self.clear = fn('glClearTexSubImage',None,U,I,I,I,I,I,I,I,U,U,P)
        self.queries = fn('glGenQueries',None,I,P)
        g.disable(0x0B44)  # both windings
        for loc in range(2,6):
            g.disable_attribute(g.vao,loc)
        fn('glVertexArrayVertexBuffer',None,U,U,U,S,I)(g.vao,0,g.buffers[VERTICES],0,12)
        fn('glVertexArrayAttribBinding',None,U,U,U)(g.vao,1,1)
        fn('glVertexArrayAttribIFormat',None,U,U,I,U,U)(g.vao,1,1,UINT,0)
        fn('glVertexArrayAttribBinding',None,U,U,U)(g.vao,2,2)
        fn('glVertexArrayAttribIFormat',None,U,U,I,U,U)(g.vao,2,1,UINT,0)
        layers = np.arange(self.n,dtype='u4')
        g._put(INSTANCES,np.column_stack((layers,layers)))
        g._put(FRAME,faces)
        g._check('triangle setup')

    def check_projection(self,sample,reference):
        g = self.g
        g._put(VERTICES,sample)
        g._put(SERIAL,np.arange(len(sample),dtype='u4'))
        g.enable_attribute(g.vao,2)
        g._put(COMMANDS,np.array([len(sample),self.n,0,0],'u4'))
        out = np.empty(reference.shape,'f4')
        g._store(SAMPLES,out.nbytes)
        g.use(self.inspect)
        g.enable(DISCARD)
        g.arrays(0,0,1,0)
        g.disable(DISCARD)
        g.disable_attribute(g.vao,2)
        g.barrier(0x0200)
        g.read(g.buffers[SAMPLES],0,out.nbytes,out.ctypes.data)
        g._check('projection check')
        error = abs(out-reference)
        check(np.allclose(out,reference,atol=5.e-6,rtol=2.e-6),'projection error',error.max())
        return dict(vertices_per_face=len(sample),clip_vectors=self.n*len(sample),
                    maximum_absolute_component_error=float(error.max()))

    def draw(self,work):
        self.clear(self.tex,0,0,0,0,self.side,self.side,self.n,0x1902,FLOAT,None)
        self.g.elements(4,UINT,*work,0)

    def depth(self,work):
        self.draw(work)
        z = np.empty((self.n,self.side,self.side),'f4')
        self.g.texture_read(self.tex,0,0x1902,FLOAT,z.nbytes,z.ctypes.data)
        self.g._check('depth readback')
        check(np.all((z>=0)&(z<=1)),'invalid depth')
        return z

    def timing(self,dense,culled):
        g = self.g
        ids = (U*(2*(WARMUP+RUNS)))()
        self.queries(len(ids),ids)
        pending = []
        for i in range(WARMUP+RUNS):
            for which in (i%2,1-i%2):
                query = ids[len(pending)]
                work = (dense,culled)[which]
                g.begin(ELAPSED,query)
                start = time.perf_counter_ns()
                self.draw(work)
                cpu = time.perf_counter_ns()-start
                g.end(ELAPSED)
                pending.append((query,which,cpu))
        samples = [[],[]]
        for query,which,cpu in pending[2*WARMUP:]:
            gpu = C.c_uint64()
            g.timer(query,0x8866,C.byref(gpu))
            check(gpu.value>0,'empty GPU query')
            samples[which].append((cpu,gpu.value))
        g._check('timing')
        return [dict(cpu_submit_ms_p50_p95=s[:,0].tolist(),gpu_ms_p50_p95=s[:,1].tolist())
                for s in map(stats,samples)]

    def compare(self,vertices,triangles,faces):
        start = time.perf_counter_ns()
        cmd,keep = prepare(vertices,triangles,faces)
        prep_ms = (time.perf_counter_ns()-start)/1e6
        audit(vertices,triangles,faces,cmd,keep)
        rejected = commands(~keep,len(triangles))
        dense = np.array([[triangles.size,self.n,0,0,0]],'u4')
        check(int(cmd[:,0].sum()+rejected[:,0].sum())==self.n*triangles.size,'incomplete partition')
        self.g._put(INDICES,triangles)
        self.g._put(COMMANDS,np.concatenate((dense,cmd,rejected)))
        self.g.use(self.cast)
        full = (0,1)
        subset = (dense.nbytes,len(cmd))
        discarded = (dense.nbytes+cmd.nbytes,len(rejected))
        a,b = self.depth(full),self.depth(subset)
        check(np.count_nonzero(a) and np.array_equal(a.view('u4'),b.view('u4')),'D32F mismatch')
        check(not self.depth(discarded).any(),'omitted triangles produced coverage')
        direct,culled = self.timing(full,subset)
        direct.update(commands=1,triangle_instances=len(triangles)*self.n,
                      depth_sha256=hashlib.sha256(a).hexdigest())
        culled.update(commands=len(cmd),triangle_instances=int(cmd[:,0].sum())//3,
                      depth_sha256=hashlib.sha256(b).hexdigest())
        return dict(triangles=len(triangles),classic_body_included=True,
                    depth_samples=a.size,nonempty_faces=int(np.count_nonzero(a.any(axis=(1,2)))),
                    covered_texels=int(np.count_nonzero(a)),depth_bit_mismatches=0,
                    omitted_only_covered_texels=0,cluster_triangles=CLUSTER,cluster_face_pairs=keep.size,
                    rejected_cluster_face_pairs=int((~keep).sum()),cpu_prepare_once_ms=round(prep_ms,4),
                    dense=direct,culled=culled),a


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--tick',type=int,default=17)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    src = shaders()
    vertices,indices,nonzero,faces,sample,reference,meta = recover(args.folder,args.tick)
    with Renderer(SIDE,SIDE) as g:
        replay = Replay(g,src,faces)
        projection = replay.check_projection(sample,reference)
        g._put(VERTICES,vertices)
        full,a = replay.compare(vertices,indices,faces)
        subset,b = replay.compare(vertices,indices[nonzero],faces)
        # Removing geometry cannot move the nearest reversed-Z sample
        # towards a light. Quantify changed depths separately from holes.
        check(np.all(b<=a),'subset introduced a nearer occluder')
        delta = dict(lost_coverage=int(np.count_nonzero((a>0)&(b==0))),
                     changed_nearest_at_covered_texels=int(np.count_nonzero((a>b)&(b>0))),
                     newly_covered=0,changed_faces=int(np.count_nonzero((a!=b).any(axis=(1,2)))))
        report = dict(spdx='GPL-3.0-or-later',device=g.info['device'],gl=g.info['gl'],requires=EXT,
                      glsl_sha256={k:hashlib.sha256(v.encode()).hexdigest() for k,v in src.items()},
                      sample=meta,projection=projection,all_recovered=full,nonzero_base_alpha=subset,
                      effect_of_omitting_zero_base_alpha=delta,
                      warmup_pairs=WARMUP,measured_pairs=RUNS,
                      method=[
                          'Replay one camera-follow sample including the classic body and linked non-HUD attachments.',
                          'Check projected clip coordinates against double-precision world calculations on each face.',
                          'Compare every reversed D32F bit with dense rendering. Separately rasterize only rejected clusters and require zero coverage.',
                          'Each timed pose clears all layers and issues one MDI. GPU and Python submission exclude decode, skinning, cluster preparation, upload, readback and receiver work.',
                          'CPU preparation is one untuned NumPy run for bounds, plane tests and command generation.'],
                      limits=[
                          'Both windings are opaque. The second comparison only removes zero base alpha. Neither models texture discard, transmission or material casting policy.',
                          'Projection uses admitted ideal face interiors without guard bands. No live viewer timing or coverage claim.'])
    text = json.dumps(report,indent=2,allow_nan=False)+'\n'
    if args.record:
        TARGET.write_text(text,encoding='utf-8',newline='\n')
    print(text,end='')


if __name__=='__main__':
    main()
