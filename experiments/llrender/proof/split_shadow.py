# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare cached shadow topology on full moving avatar receivers and a ground plane."""
import argparse
import ctypes as C
from collections import Counter, defaultdict
import json
from pathlib import Path

import triangle_replay as tr
import triangle_repetition as rpt
import avatar_proxy as ap
import numpy as np
from replay import require, sha
from room_gpu import Renderer, VERTICES, INDICES, COMMANDS, U, I, P, UINT, COLOUR, FRAMEBUFFER
from split_filter import Filter, SIDE, controls, edge_test, pages, shaders
from split_receivers import receivers

TARGET = tr.TARGET.with_name('split-shadow.json')
MODES = dict(mm1=(1,50000), mm2=(2,50000), mm4=(4,50000),
             topology50=(0,50000), topology20=(0,20000))


def surfaces(g,src,extra,v,ref):
    # Read a triangle ID alongside each reference depth, with the same
    # coverage and early depth decision. Do not infer planes from neighbours.
    gl = tr.Replay(g,dict(src,solid=src['receiverID']),extra,side=SIDE)
    fn = g.ctx['fn']
    tex = U()
    fn('glCreateTextures',None,U,I,P)(0x8C1A,1,C.byref(tex))
    fn('glTextureStorage3D',None,U,I,U,I,I,I)(tex,1,0x8236,SIDE,SIDE,6)  # R32UI
    fn('glNamedFramebufferTexture',None,U,U,U,I)(gl.fb,COLOUR,tex,0)
    fn('glNamedFramebufferDrawBuffer',None,U,U)(gl.fb,COLOUR)
    require(fn('glCheckNamedFramebufferStatus',U,U,U)(gl.fb,FRAMEBUFFER)==0x8CD5,'ID framebuffer')
    gl.clear(tex,0,0,0,0,SIDE,SIDE,6,0x8D94,UINT,None)
    g._put(VERTICES,v)
    g._put(INDICES,ref)
    g._put(COMMANDS,np.array([[ref.size,6,0,0,0]],'u4'))
    g.use(gl.cast)
    body = gl.depth((0,1))
    ids = np.empty(body.shape,'u4')
    g.texture_read(tex,0,0x8D94,UINT,ids.nbytes,ids.ctypes.data)
    g._check('full-detail receiver triangle')
    require(np.array_equal(ids>0,body>0) and ids.max()<=len(ref),'triangle IDs')
    active = v[ref.ravel()]
    a,b,c = active.astype(float).reshape(-1,3,3).transpose(1,0,2)
    normal = np.cross(b-a,c-a)
    normals = []
    for layer in ids:
        selected = normal[layer[layer>0]-1]
        length = np.linalg.norm(selected,axis=1)
        require((length>0).all(),'rasterized zero area triangle')
        normals.append(selected/length[:,None])
    return body,active,normals


def streams(body,extra,faces,active,normals):
    # Batch by receiver view. No thinning or visibility-based selection.
    blocks = [[] for _ in range(7)]
    slopes = [[] for _ in range(7)]
    parallel = 0
    for view,face,xyz,slope,fallback in receivers(body,extra,faces,active,normals):
        block = np.empty((len(xyz),4),'f4')
        block[:,:3] = xyz
        block[:,3] = face
        blocks[view].append(block)
        slopes[view].append(slope)
        parallel += fallback
    require(all(blocks),'missing receiver direction')
    return [np.concatenate(group) for group in blocks],[np.concatenate(s) for s in slopes],parallel


def delta(a,b):
    # Denominators include the complete receiver set and the union of
    # nontrivially shadowed samples to expose dilution by empty ground.
    difference = b-a
    absolute = abs(difference)
    return Counter(samples=len(a),shadow_union=int(((a<.99)|(b<.99)).sum()),
                   absolute_sum=float(absolute.sum(dtype=float)),
                   brighter_10=int((difference>.10).sum()),darker_10=int((difference<-.10).sum()),
                   changed_50=int((absolute>.5).sum()),
                   half_crossings=int(((a<.5)!=(b<.5)).sum()))


def metrics(row):
    changed = row['brighter_10']+row['darker_10']
    require(row['shadow_union']>0 and changed<=row['shadow_union'],'empty shadows')
    return dict(**row,mean_absolute_pp=round(100*row['absolute_sum']/row['samples'],5),
                changed_10_pct=round(100*changed/row['samples'],5),
                changed_10_pct_of_union=round(100*changed/row['shadow_union'],5))


def measure(folder,record,g,src,filt,caches,timing,filter_time,all_errors):
    tick = record['tick']
    bounds, = [bounds for t,_,bounds,_ in tr.st.assignments(folder) if t==tick]
    scene = rpt.vr.sample(folder/'packets'/f'{tick}.m1')
    _,faces,lamps = rpt.point_faces(scene,bounds)
    v,tri,nz,parts,_,_,_,meta = ap.geometry(folder,tick)
    require(meta['geometry_sha256']==record['geometry_sha256'] and
            not meta['recovered']['parts_outside_padded_body_bounds'],'different or incomplete geometry')
    extra,_ = ap.body_views(folder,tick,v)
    ref = np.ascontiguousarray(tri[nz],dtype='u4')
    variants = dict(full=ref)
    for name,(mm,goal) in MODES.items():
        # Scale the reducer's coordinates alone. One millimetre in the
        # reduced scale corresponds to mm millimetres in scene units.
        shape = v/mm if mm else v
        mode = 'mm1' if mm else 'safe'
        variants[name],_,hits,misses = ap.proxy(shape,tri,parts,caches[name],mode,goal)
    require(lamps==record['lamps'] and len(faces)==record['faces'],'light admission changed')
    # Receiver generation has its own six-layer target, outside GPU timings.
    body,active,normals = surfaces(g,src,extra,v,ref)
    queries,slopes,parallel = streams(body,extra,faces,active,normals)
    gl = tr.Replay(g,src,faces,side=SIDE)
    commands,work,counts = [],{},{}
    offset = base = 0
    for name,ids in variants.items():
        # Cull both candidates and the full reference by the same test.
        cmd,mask = tr.prepare(v,ids,faces)
        tr.audit(v,ids,faces,cmd,mask)
        cmd[:,2] += base
        commands.append(cmd)
        work[name] = [(offset,len(cmd))]
        offset += cmd.nbytes
        base += ids.size
        counts[name] = dict(triangles=len(ids),submitted=int(cmd[:,0].sum())//3,commands=len(cmd))
    g._put(INDICES,np.concatenate(list(variants.values())))
    g._put(COMMANDS,np.concatenate(commands))
    g.use(gl.cast)
    for name,values in rpt.times(gl,work).items():
        timing[name].extend(values)
    references = []
    unresolved = []
    per_pose = {}
    for name,jobs in work.items():
        depth = rpt.read(gl,jobs)
        if name=='full':
            require(sha(depth)==record['depth_sha256'],'full-depth regression')
        else:
            require(depth.any(),'empty reduced geometry')
        table = pages(len(faces),tick)
        errors = defaultdict(Counter)
        for view,q in enumerate(queries):
            # Repeat identical SSBO input for separate filter cost on rear.
            times = filter_time if view==0 and name=='full' else None
            value = filt.evaluate(gl,table,q,timing=times)
            require(value.min()>=0 and value.max()<=1,'bad visibility')
            plane = filt.evaluate(gl,table,q,slopes=slopes[view],timing=times)
            # A plane through the lamp or entirely outside the near/far
            # interval has no admissible local slope. Retain the centre
            # comparison for these samples only, and count them.
            invalid = plane[:,0]<0
            plane[invalid] = value[invalid]
            require(plane.min()>=0 and plane.max()<=1,'bad plane visibility')
            value = np.column_stack((value,plane))
            if name=='full':
                unresolved.append(int(invalid.sum()))
                references.append(value)
                continue
            require(int(invalid.sum())==unresolved[view],'slope eligibility varied with topology')
            for j,method in enumerate(('linear','cubic','planeLinear','planeCubic')):
                sample = delta(references[view][:,j],value[:,j])
                for group in (['avatar','rear'] if view==0 else ['avatar'] if view<6 else ['ground']):
                    key = method+'_'+group
                    errors[key].update(sample)
                    all_errors[name][key].update(sample)
        if errors:
            per_pose[name] = {k:metrics(row) for k,row in errors.items()}
    print(tick,lamps,len(faces),[c['triangles'] for c in counts.values()],sum(map(len,queries)),flush=True)
    return dict(tick=tick,lamps=lamps,faces=len(faces),reused=hits,rebuilt=misses,
                reference_sha256=record['depth_sha256'],body_pixels=int(np.count_nonzero(body)),
                samples_by_view=list(map(len,queries)),parallel=parallel,no_plane_taps=unresolved,
                geometry=counts,errors=per_pose)


def run(folder):
    src = shaders()
    caches,timing,filter_time = defaultdict(dict),defaultdict(list),defaultdict(list)
    errors = defaultdict(lambda:defaultdict(Counter))
    prior = json.loads(rpt.TARGET.read_bytes())['poses']
    with Renderer(SIDE,SIDE) as gpu:
        filt = Filter(gpu,src)
        control = controls(gpu,src,filt)
        edge = edge_test(gpu,src,filt)
        poses = [measure(folder,record,gpu,src,filt,caches,timing,filter_time,errors)
                 for record in prior]
        require(len(poses)==6 and sum(p['faces'] for p in poses)==138,'incomplete run')
        result = dict(spdx='GPL-3.0-or-later',device=gpu.info['device'],gl=gpu.info['gl'],
                      glsl_sha256={k:sha(s.encode()) for k,s in src.items()},
                      side=SIDE,guard=rpt.vr.GUARD,interior=rpt.vr.CORE,
                      controls=control,edge=edge,warmup=rpt.WARM,runs_per_pose=rpt.RUNS)
    summary = {}
    for name,values in timing.items():
        counts = sum((Counter(p['geometry'][name]) for p in poses),Counter())
        summary[name] = dict(**counts,gpu_ms_p50_p95=tr.stats(values).tolist(),
                             errors={k:metrics(row) for k,row in errors[name].items()})
    return dict(**result,summary=summary,
                filter_ms_per_million_p50_p95={k:tr.stats(v).tolist() for k,v in filter_time.items()},
                scope=['One captured linked avatar, six sparse poses. Point lights only. No FPS estimate.',
                       'Nonzero-base-alpha geometry with both windings opaque. Empty static field for error isolation.',
                       'Every full-detail visible texel in six directions and a synthetic 4 m square floor, per admitted lamp face.',
                       'Per-receiver comparison at matched filter and bias. Union means either visibility below 99%.',
                       'Plane variants use the exact full-detail triangle normal with parallel axial bias. Empty tap sets fall back to centre comparisons.',
                       'Shadow GPU elapsed includes guard clear and culled multi-draw only. Excludes skinning, copies, uploads and preparation.',
                       'Filter GPU elapsed is a separate vertex probe over the entire rear stream with SSBO input and output.',
                       'The reduction target applies to the first seen shape per topology. No animation error bound.'],
                poses=poses)


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    result = run(args.folder)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(result['filter_ms_per_million_p50_p95'])
    for name,row in result['summary'].items():
        print(name,row['submitted'],row['gpu_ms_p50_p95'],{k:v['changed_10_pct'] for k,v in row['errors'].items()})
