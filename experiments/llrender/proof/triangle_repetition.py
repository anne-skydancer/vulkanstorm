# SPDX-License-Identifier: GPL-3.0-or-later
"""Isolate repeated projection of one complete avatar into guarded point shadow faces."""
import argparse
from collections import Counter, defaultdict
import ctypes as C
import json
from pathlib import Path
import time

import triangle_replay as tr  # single-thread BLAS before importing NumPy
import numpy as np
import virtual_replay as vr
from replay import require, sha
from room_gpu import Renderer, VERTICES, INDICES, COMMANDS, ELAPSED, FLOAT, UINT, U

TARGET = tr.TARGET.with_name('triangle-repetition.json')
WARM, RUNS = 5, 24
SIDE = vr.CELL
PRIMITIVES, VERTEX_INVOCATIONS = 0x82EF, 0x82F0


def point_faces(sample,bounds):
    # World-aligned viewer cube order (-Z,+X,-X,+Y,-Y,+Z).
    x,y,f = np.asarray(vr.axes((0,0,0,1)))
    basis = [(x,y,f),(-f,y,x),(f,y,-x),(x,-f,y),(x,f,-y),(-x,y,-f)]
    lo,hi = np.array(bounds).reshape(2,3)
    centre,half = (lo+hi)*.5,(hi-lo)*.5+vr.PAD
    accepted = vr.point_sets(sample.lamps,sample.eye,set(),set())[1]
    lamps = 0
    views = []
    for lamp in sample.lamps:
        if lamp.key not in accepted:
            continue
        require(not lamp.spot,'expected point lamp')
        origin = np.asarray(lamp.position)-centre
        far = 1.5*lamp.radius
        count = len(views)
        for right,up,front in basis:
            guard = SIDE/vr.CORE
            if vr.overlaps(-origin,half,front,right,up,guard,guard,.05,far):
                views.append([(*origin,.05),(*(right/guard),0),(*(up/guard),0),(*front,far)])
        expected = vr.poses(lamp,[(centre,half)])['guarded_point']
        require(len(views)-count==expected,'face admission mismatch')
        lamps += expected>0
    return centre,np.array(views,'f4'),lamps


def draw(gl,work):
    gl.clear(gl.tex,0,0,0,0,SIDE,SIDE,gl.n,0x1902,FLOAT,None)
    for offset,count in work:
        gl.g.elements(4,UINT,offset,count,0)


def read(gl,work):
    draw(gl,work)
    depth = np.empty((gl.n,SIDE,SIDE),'f4')
    gl.g.texture_read(gl.tex,0,0x1902,FLOAT,depth.nbytes,depth.ctypes.data)
    gl.g._check('guarded point depth')
    return depth.view('u4')


def query_value(g,q):
    value = C.c_uint64()
    g.timer(q,0x8866,C.byref(value))
    return value.value


def pipeline_stats(gl,work):
    # Independent GPU counters, outside all timing queries.
    g = gl.g
    ids = (U*2)()
    gl.queries(2,ids)
    g.begin(PRIMITIVES,ids[0])
    g.begin(VERTEX_INVOCATIONS,ids[1])
    draw(gl,work)
    g.end(VERTEX_INVOCATIONS)
    g.end(PRIMITIVES)
    values = [query_value(g,q) for q in ids]
    g._check('pipeline statistics')
    return dict(submitted=values[0],vertex_invocations=values[1])


def times(gl,work):
    g = gl.g
    ids = (U*(len(work)*(WARM+RUNS)))()
    gl.queries(len(ids),ids)
    pending = []
    order = list(work)
    for i in range(WARM+RUNS):
        for name in order:
            q = ids[len(pending)]
            g.begin(ELAPSED,q)
            draw(gl,work[name])
            g.end(ELAPSED)
            if i>=WARM:
                pending.append((name,q,True))
            else:
                pending.append((name,q,False))
        order=order[1:]+order[:1]
    out=defaultdict(list)
    for name,q,record in pending:
        if record:
            out[name].append(query_value(g,q))
    g._check('GPU timing')
    return out


def measure(gl,v,tri,faces):
    g = gl.g
    n = len(faces)
    require(n>=16 and tri.dtype==np.uint32,'unsupported geometry')
    start = time.perf_counter()
    kept,mask = tr.prepare(v,tri,faces)
    prep = (time.perf_counter()-start)*1000
    tr.audit(v,tri,faces,kept,mask)
    dropped = tr.commands(~mask,len(tri))
    # One instance per layer. Compare the same work in N calls and one
    # multi-draw. Use the same first 1/4/16 face commands to vary repetition.
    one_each = np.array([[tri.size,1,0,0,i] for i in range(n)],'u4')
    instanced = np.array([[tri.size,n,0,0,0]],'u4')
    g._put(INDICES,tri)
    g._put(COMMANDS,np.concatenate((one_each,instanced,kept,dropped)))
    g.use(gl.cast)
    stride = one_each.strides[0]
    offset = one_each.nbytes + instanced.nbytes
    work = dict(clear=[],one=[(0,1)],four=[(0,4)],sixteen=[(0,16)],
                separate=[(i*stride,1) for i in range(n)],batch=[(0,n)],
                instanced=[(one_each.nbytes,1)],culled=[(offset,len(kept))])
    dense = read(gl,work['batch'])
    require(np.any(dense),'empty raster')
    for name in ('separate','instanced','culled'):
        require(np.array_equal(dense,read(gl,work[name])),'different depth for '+name)
    require(not np.any(read(gl,[(offset+kept.nbytes,len(dropped))])),'excluded geometry cast a shadow')
    stats = {k:pipeline_stats(gl,w) for k,w in work.items() if w}
    for key,count in [('one',1),('four',4),('sixteen',16),('separate',n),('batch',n),('instanced',n)]:
        require(stats[key]['submitted']==count*len(tri),'primitive count for '+key)
    require(stats['culled']['submitted']*3==int(kept[:,0].sum()),'culled primitive count')
    require(int(kept[:,0].sum()+dropped[:,0].sum())==n*tri.size,'incomplete partition')
    result = dict(triangles=len(tri),nonempty_faces=int(dense.any(axis=(1,2)).sum()),
                  texels=dense.size,covered=int(np.count_nonzero(dense)),
                  mismatch=0,discarded_coverage=0,depth_sha256=sha(dense),
                  counters=stats)
    return result,times(gl,work),prep


def run(folder):
    src = tr.shaders()
    prior = json.loads(tr.st.TARGET.read_bytes())['samples']
    hashes = {s['tick']:s['geometry_sha256'] for s in prior}
    rows, timings, totals, plans = [],defaultdict(list),Counter(),[]
    with Renderer(SIDE,SIDE) as gpu:
        # Only use the historical assignments to identify the followed avatar.
        # The old 16-lamp and face admission decisions are discarded.
        for tick,key,bounds,_ in tr.st.assignments(folder):
            scene = vr.sample(folder/'packets'/f'{tick}.m1')
            centre,faces,lamps = point_faces(scene,bounds)
            xyz,indices,nz,coverage,digest = tr.st.geometry(folder,tick,key,bounds)
            require(hashes[tick]==digest and coverage['complete_linked_geometry'] and
                    not coverage['parts_outside_padded_body_bounds'],'incomplete recovered avatar')
            v = np.ascontiguousarray(xyz-centre,dtype='f4')
            # Full-detail geometry of every part with nonzero base alpha.
            # Texture alpha testing and transmission are outside this test.
            tri = np.ascontiguousarray(indices[nz],dtype='u4')
            require(len(tri)==len(indices)-coverage['zero_base_alpha'],'material subset')
            gl = tr.Replay(gpu,src,faces,side=SIDE)
            gsample = np.linspace(0,len(v)-1,512,dtype=int)
            reference=[]
            for face in faces.astype(float):
                x,y,d = face[1:,:3] @ (xyz[gsample]-centre-face[0,:3]).T
                near,far = face[0,3],face[3,3]
                reference.append(np.stack((x,y,near*(far-d)/(far-near),d),axis=1))
            gl.check_projection(v[gsample],np.array(reference))
            gpu._put(VERTICES,v)
            row,results,cost = measure(gl,v,tri,faces)
            row.update(tick=tick,geometry_sha256=digest,lamps=lamps,faces=len(faces))
            rows.append(row)
            totals.update({k:row[k] for k in ('triangles','nonempty_faces','texels','faces','lamps')})
            for k,counts in row['counters'].items():
                totals[k+'_submitted']+=counts['submitted']
                totals[k+'_vertex_invocations']+=counts['vertex_invocations']
            for name,ns in results.items():
                timings[name].extend(ns)
            plans.append(cost)
            print('tick',tick,'lamps',lamps,'faces',len(faces),'triangles',len(tri),flush=True)
        require(len(rows)==len(hashes)==6,'incomplete pose series')
        stable = dict(spdx='GPL-3.0-or-later',device=gpu.info['device'],gl=gpu.info['gl'],
                      glsl_sha256={k:sha(s.encode()) for k,s in src.items()},
                      side=SIDE,interior=vr.CORE,guard=vr.GUARD,cluster=tr.CLUSTER,
                      warmup=WARM,runs_per_pose=RUNS,summary=dict(totals),poses=rows)
    return dict(**stable,gpu_ms_p50_p95={k:tr.stats(v).tolist() for k,v in timings.items()},
                python_prep_ms_p50_p95=np.percentile(plans,[50,95]).round(4).tolist(),
                scope=['Six earlier poses of one camera-followed avatar. Point lights only, cold admission per census.',
                       'Full-detail nonzero-base-alpha geometry with both windings opaque. No textures, transmission or scene occluders.',
                       'GPU elapsed includes the same full array clear in all variants. One, four and sixteen are nested face subsets.',
                       'Separate, batch, instanced and culled must agree at every depth bit across all candidate faces including guards.',
                       'Excludes CPU preparation, upload, skinning, live copies, crowd rendering and receiver filtering. No FPS projection.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    result=run(args.folder)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(result['summary'])
    print(result['gpu_ms_p50_p95'],result['python_prep_ms_p50_p95'])
