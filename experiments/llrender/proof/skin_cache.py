# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline GL transform feedback for one current pose shared by all retained point shadow views."""
import _ctypes
import argparse
from collections import Counter, defaultdict
import ctypes as C
import itertools
import json
import os
from pathlib import Path
import tempfile

import reuse_skin as skin
import numpy as np
from replay import require, sha
from room_gpu import Renderer, VERTICES, INDICES, COMMANDS, U, I, S, B, FLOAT, DISCARD, ELAPSED

rr,tr,rpt = skin.rr,skin.tr,skin.rpt
TARGET = skin.TARGET.with_name('skin-cache.json')
STRIDE = dict(world=12,matrix=48)
XFB_BUFFER, XFB_WRITTEN = 0x8C8E,0x8C88
VERTEX_ATTRIB_ARRAY_BARRIER_BIT, TRANSFORM_FEEDBACK_BARRIER_BIT = 0x0001,0x0800


def sources(cast):
    # Keep the reference skin code in both vertex-only producers. For the
    # matrix consumer restore the affine row and run the original shadow body.
    prefix,body = cast.split('#define main castShadow')
    header = prefix.split('/*',1)[0]
    return dict(
        world_write=prefix+"""
layout(xfb_buffer=0, xfb_offset=0, xfb_stride=12) out vec3 posed;
layout(location=0) in vec3 position;
void main() {
    posed = (getObjectSkinnedTransform() * vec4(position,1.0)).xyz;
}
""",
        world_read=header+"""
layout(location=4) in vec3 posed;
void main() {
    vec4 pos = lamps[gl_BaseInstance].view * vec4(posed,1.0);
    gl_Position = lamps[gl_BaseInstance].projection * pos;
    gl_Layer = gl_BaseInstance;
}
""",
        matrix_write=prefix+"""
layout(xfb_buffer=0, xfb_offset=0, xfb_stride=48) out vec4 m0;
layout(xfb_buffer=0, xfb_offset=16) out vec4 m1;
layout(xfb_buffer=0, xfb_offset=32) out vec4 m2;
void main() {
    mat4 m = getObjectSkinnedTransform();
    m0 = vec4(m[0].xyz,m[3].x);
    m1 = vec4(m[1].xyz,m[3].y);
    m2 = vec4(m[2].xyz,m[3].z);
}
""",
        matrix_read=header+'#define main castShadow'+body+"""
layout(location=4) in vec4 m0;
layout(location=5) in vec4 m1;
layout(location=6) in vec4 m2;
mat4 getObjectSkinnedTransform() {
    return mat4(vec4(m0.xyz,0.0),vec4(m1.xyz,0.0),vec4(m2.xyz,0.0),vec4(m0.w,m1.w,m2.w,1.0));
}
""")


class Cache:
    def __init__(self,g,src,solid):
        self.g = g
        fn = g.ctx['fn']
        self.bind = fn('glBindVertexArray',None,U)
        self.bind_base = fn('glBindBufferBase',None,U,U,U)
        self.begin = fn('glBeginTransformFeedback',None,U)
        self.end = fn('glEndTransformFeedback',None)
        self.points = fn('glDrawArrays',None,U,I,I)
        self.vaos,self.buffers = (U*2)(),(U*2)()
        fn('glCreateVertexArrays',None,I,C.c_void_p)(2,self.vaos)
        fn('glCreateBuffers',None,I,C.c_void_p)(2,self.buffers)
        self.jobs = {}
        for i,(name,stride) in enumerate(STRIDE.items()):
            vao,buf = self.vaos[i],self.buffers[i]
            write = g.ctx['program']([(0x8B31,src[name+'_write'])])
            read = g.ctx['program']([(0x8B31,src[name+'_read']),(0x8B30,solid)])
            self.jobs[name] = (write,buf,read,vao)
            fn('glVertexArrayElementBuffer',None,U,U)(vao,g.buffers[INDICES])
            vb = fn('glVertexArrayVertexBuffer',None,U,U,U,S,I)
            vb(vao,4,buf,0,stride)
            def attr(loc,binding,components,offset):
                g.enable_attribute(vao,loc)
                fn('glVertexArrayAttribBinding',None,U,U,U)(vao,loc,binding)
                fn('glVertexArrayAttribFormat',None,U,U,I,U,B,U)(vao,loc,components,FLOAT,0,offset)
            if name=='world':
                attr(4,4,3,0)
            else:
                vb(vao,0,g.buffers[VERTICES],0,36)
                attr(0,0,3,0)
                for j in range(3):
                    attr(4+j,4,4,16*j)
        g._check('feedback setup')

    def allocate(self,count):
        self.count = count
        for name,(_,buf,_,_) in self.jobs.items():
            self.g.allocate(buf,count*STRIDE[name],None,0x88E2)  # STREAM_COPY
        self.g._check('feedback allocation')

    def prepare(self,gl,mode,query=None):
        g = self.g
        self.bind(g.vao)
        if mode=='retained':
            g.use(gl.cast)
            return
        write,buf,read,vao = self.jobs[mode]
        g.use(write)
        g.enable(DISCARD)
        self.bind_base(XFB_BUFFER,0,buf)
        if query is not None:
            g.begin(XFB_WRITTEN,query)
        self.begin(0)  # GL_POINTS, one vertex for each input slot
        self.points(0,0,self.count)
        self.end()
        if query is not None:
            g.end(XFB_WRITTEN)
        self.bind_base(XFB_BUFFER,0,0)
        g.disable(DISCARD)
        # Same context, ordered transform feedback. Explicitly fence off the
        # write stage before rebinding the output as a vertex stream.
        g.barrier(VERTEX_ATTRIB_ARRAY_BARRIER_BIT | TRANSFORM_FEEDBACK_BARRIER_BIT)
        self.bind(vao)
        g.use(read)

    def times(self,gl,work):
        g = self.g
        orders = list(itertools.permutations(('retained',*STRIDE)))
        require(rpt.RUNS%len(orders)==0,'unbalanced permutations')
        ids = (U*(3*(rpt.WARM+rpt.RUNS)))()
        gl.queries(len(ids),ids)
        pending = []
        for i in range(-rpt.WARM,rpt.RUNS):
            for name in orders[i%len(orders)]:
                q = ids[len(pending)]
                g.begin(ELAPSED,q)
                self.prepare(gl,name)
                rpt.draw(gl,work)
                g.end(ELAPSED)
                pending.append((name,q))
        out = defaultdict(list)
        for name,q in pending[3*rpt.WARM:]:
            ns = rpt.query_value(g,q)
            require(ns>0,'empty GPU query')
            out[name].append(ns)
        self.bind(g.vao)
        g._check('feedback timing')
        return out


def compact(parts,xyz,tri):
    # Eliminate gaps belonging to zero-base-alpha parts. Keep the vertex
    # order and every vertex slot of every included part for all variants.
    # No per-face vertex remap or camera-dependent compacting.
    remap = np.full(len(xyz),-1,'i4')
    subset = []
    count = 0
    for part,first,kind in parts:
        n = len(part.vertices)
        remap[first:first+n] = np.arange(count,count+n)
        subset.append((part,count,kind))
        count += n
    require(np.array_equal(remap[remap>=0],np.arange(count)) and
            np.all(remap[tri]>=0),'invalid vertex compaction')
    return subset,xyz[remap>=0],remap[tri].astype('u4')


def compare(reference,actual):
    require(actual.any() and np.isfinite(actual.view('f4')).all(),'invalid cache raster')
    changed = reference!=actual
    shared = (reference!=0)&(actual!=0)
    lost = int(np.count_nonzero((reference!=0)&(actual==0)))
    gained = int(np.count_nonzero((reference==0)&(actual!=0)))
    mismatch = int(changed.sum())
    require(mismatch==lost+gained+int(np.count_nonzero(changed&shared)),'depth accounting')
    return dict(mismatch=mismatch,lost=lost,gained=gained,depth_only=mismatch-lost-gained,
                changed_faces=int(changed.any(axis=(1,2)).sum()),depth_sha256=sha(actual))


def pose(g,cache,shaders,folder,tick,key,bounds,lib,prior):
    scene = rpt.vr.sample(folder/'packets'/f'{tick}.m1')
    centre,faces,lamps = rpt.point_faces(scene,bounds)
    parts = []
    def visit(part,offset,kind):
        if part.material.base[3]!=0:
            parts.append((part,offset,kind))
    xyz,indices,nz,coverage,digest = tr.st.geometry(folder,tick,key,bounds,on_part=visit)
    require(digest==prior['geometry_sha256'] and lamps==prior['lamps'] and len(faces)==prior['faces']
            and coverage['complete_linked_geometry'] and not coverage['parts_outside_padded_body_bounds'],
            'changed pose or light census')
    tri = np.ascontiguousarray(indices[nz],'u4')
    views = rr.matrices(centre,faces)
    kept,_,_ = rr.native(lib,parts,xyz,tri,views)
    rr.partition(parts,np.asarray(xyz-centre,'f4'),tri,faces,kept,lib.blockSize())
    parts,xyz,tri = compact(parts,xyz,tri)
    gl = tr.Replay(g,shaders,faces,side=rpt.SIDE)
    skin.upload(g,parts,xyz,views)
    cache.allocate(len(xyz))
    g._put(INDICES,tri)
    g._put(COMMANDS,kept)
    work = [(0,len(kept))]
    cache.prepare(gl,'retained')
    reference = rpt.read(gl,work)
    require(reference.any() and sha(reference)==prior['depth_sha256'],'retained skin reference changed')
    stats = {'retained':rpt.pipeline_stats(gl,work)}
    variants = {}
    for name in STRIDE:
        q = U()
        gl.queries(1,C.byref(q))
        cache.prepare(gl,name,q.value)
        written = rpt.query_value(g,q.value)
        require(written==len(xyz),'incomplete transform feedback')
        variants[name] = compare(reference,rpt.read(gl,work))
        variants[name].update(points=written,bytes=written*STRIDE[name])
        stats[name] = rpt.pipeline_stats(gl,work)
    require(all(v['submitted']==prior['counters']['kept']['submitted'] for v in stats.values()),
            'retained triangle count changed')
    timings = cache.times(gl,work)
    return dict(tick=tick,geometry_sha256=digest,faces=len(faces),lamps=lamps,texels=reference.size,
                covered=int(np.count_nonzero(reference)),depth_sha256=sha(reference),vertices=len(xyz),
                commands=len(kept),commands_sha256=sha(kept),counters=stats,variants=variants,
                gpu_ms_p50_p95={k:tr.stats(t).tolist() for k,t in timings.items()}),timings


def run(folder,lib):
    shaders,pins = skin.programs()
    src = sources(shaders['cast'])
    prior = json.loads(skin.TARGET.read_bytes())
    require(prior['sources']==rr.sources() and prior['shader_functions']==pins and
            prior['fixture_shader_sha256']==sha(shaders['cast'].encode()),'changed reference sources')
    rows,totals,gpu = [],Counter(),defaultdict(list)
    with Renderer(rpt.SIDE,rpt.SIDE) as g:
        require(g.info['gl'].startswith('4.6'),'expected GL 4.6')
        cache = Cache(g,src,shaders['solid'])
        for tick,key,bounds,_ in tr.st.assignments(folder):
            expected = next(p for p in prior['poses'] if p['tick']==tick)
            row,times = pose(g,cache,shaders,folder,tick,key,bounds,lib,expected)
            rows.append(row)
            for name,series in times.items():
                gpu[name].extend(series)
            totals.update({k:row[k] for k in ('faces','lamps','texels','covered','vertices','commands')})
            totals.update(submitted=row['counters']['retained']['submitted'])
            for name,variant in row['variants'].items():
                totals.update({name+'_'+k:v for k,v in variant.items() if k!='depth_sha256'})
            print(tick,row['vertices'],[v['mismatch'] for v in row['variants'].values()],flush=True)
        require(len(rows)==6 and totals['texels']==prior['summary']['texels'] and
                totals['submitted']==prior['summary']['kept_submitted'] and prior['sources']==rr.sources(),
                'incomplete replay or changed selector')
        return dict(spdx='GPL-3.0-or-later',gl=g.info['gl'],device=g.info['device'],sources=rr.sources(),
                    reference_sha256=sha(skin.TARGET.read_bytes()),shader_functions=pins,
                    cache_sha256={k:sha(s.encode()) for k,s in src.items()},stride_bytes=STRIDE,
                    interior=rpt.vr.CORE,guard=rpt.vr.GUARD,summary=dict(totals),poses=rows,
                    warmup=rpt.WARM,runs_per_pose=rpt.RUNS,
                    gpu_ms_p50_p95={k:tr.stats(t).tolist() for k,t in gpu.items()},
                    scope=['Same six poses, retained commands and bit-exact reference depths as reuse-skin.',
                           'Full nonzero-base-alpha geometry with both windings opaque. Identity skin on body and rigid parts.',
                           'One GL_POINTS transform feedback pass per cached trial, including all vertex slots of those parts.',
                           'World stores absolute float32 positions. Matrix stores weighted joint columns plus translation before the view multiply.',
                           'GPU elapsed includes fresh feedback, transition, array clear and all retained views in one layered indirect batch.',
                           'Balanced permutations. Excludes allocation, upload, selection, readback, alpha textures, scene, live submission and other avatars.',
                           'Coverage and changed bits concern D32F samples. A matching run on this GPU does not guarantee portability.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    root = tr.REPO/'.fixture-tmp/m01'
    root.mkdir(exist_ok=True,parents=True)
    os.environ['TEMP'] = os.environ['TMP'] = str(root)
    with tempfile.TemporaryDirectory(dir=root) as work:
        lib = rr.build(Path(work))
        try:
            result = run(args.folder,lib)
        finally:
            _ctypes.FreeLibrary(lib._handle)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(result['summary'])
    print(result['gpu_ms_p50_p95'])
