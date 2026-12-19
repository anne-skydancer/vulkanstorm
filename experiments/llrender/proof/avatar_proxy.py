# SPDX-License-Identifier: GPL-3.0-or-later
"""Shadow-only geometry trial. Retain all visible mesh detail for receivers."""
import argparse
from collections import Counter, defaultdict
import ctypes as C
import hashlib
import json
from pathlib import Path
import time

import triangle_replay as tr
import numpy as np

from proxy_reduce import simplify
from replay import decode, require, sha
from room_gpu import Renderer, VERTICES, INDICES, COMMANDS, ELAPSED, FLOAT, U, UINT

TARGET = tr.TARGET.with_name('avatar-proxy.json')
SIDE = 512
RUNS, WARM = 16, 4


def geometry(folder,tick):
    # A part can change topology with creator LOD. Invalidate indices on
    # changes to topology, bind positions, joint weights, UVs or normals.
    parts = []
    def visit(part,offset,kind):
        digest = hashlib.sha256(part.vertices)
        digest.update(part.indices)
        parts.append((offset,len(part.vertices),len(part.indices)//3,
                      part.material.base[3]!=0,part.material.alpha!=0 or kind=='body',
                      (part.key,part.face,digest.digest())))
    v,tri,nz,faces,sample,reference,meta = tr.recover(folder,tick,on_part=visit)
    require(sum(p[2] for p in parts)==len(tri),'part coverage')
    require(np.array_equal(nz,np.repeat([p[3] for p in parts],[p[2] for p in parts])),
            'material runs changed')
    return v,tri,nz,parts,faces,sample,reference,meta


def proxy(v,tri,parts,cache,mode,target):
    # Allocate only on new or changed geometry. Each replacement references
    # the original skinned vertices. No posed position survives the display.
    missing = []
    ranges = []
    result = []
    start = 0
    existing = 0
    for i,(offset,n,count,active,protect,key) in enumerate(parts):
        spans = tri[start:start+count]
        start += count
        if not active:
            continue
        if key in cache:
            existing += 1
        else:
            missing.append(i)
            ranges.append(spans)
    if missing:
        full_count = sum(p[2] for p in parts if p[3])
        counts = np.array([parts[i][2] for i in missing],np.uint32)
        share = max(len(counts),round(target*int(counts.sum())/full_count))
        reduced,sizes = simplify(v,np.concatenate(ranges),counts,share,mode)
        require(len(sizes)==len(counts) and int(sizes.sum())==len(reduced),'lost reduced parts')
        start = 0
        for i,k in zip(missing,sizes.tolist(),strict=True):
            offset,n,_,_,_,key = parts[i]
            rows = reduced[start:start+k]-np.uint32(offset)
            require(k>0 and rows.max()<n,'proxy crossed part boundary')
            cache[key] = rows
            start += k
    protected = []
    start = 0
    for offset,_,count,active,protect,key in parts:
        if active:
            reduced = cache[key]+np.uint32(offset)
            result.append(reduced)
            protected.append(tri[start:start+count] if protect else reduced)
        start += count
    return np.concatenate(result),np.concatenate(protected),existing,len(missing)


def body_views(folder,tick,v):
    # The avatar root's local +X supplies the front convention. Diagnose
    # the rear separately, then cover front, left, right, head and feet.
    _,key,_,views = next(row for row in tr.st.assignments(folder) if row[0]==tick)
    info = {}
    scene = decode((folder/'packets'/f'{tick}.m1').read_bytes(),details=info)
    pose, = [info[s][0] for s,o in scene.items.items() if o.key==key]
    front,left,down = np.array(tr.st.sd.axes(pose[3:7]))
    up = -down
    centre = (v.min(0)+v.max(0))*.5
    radius = np.linalg.norm(v-centre,axis=1).max()
    # Circumscribed sphere fits with a margin on all six faces.
    extra = np.zeros((6,4,4),'f4')
    for f,(axis,x,y) in zip(extra,[(front,-left,up),(-front,left,up),(left,front,up),
                                  (-left,-front,up),(down,-left,front),(up,left,front)],strict=True):
        f[0,:3] = centre-axis*radius*2.5
        f[0,3] = .05
        f[1:,:3] = x*2,y*2,axis
        f[3,3] = radius*4
    return extra,[i for i,p in enumerate(views) if p.family=='point']


def probes(z,extra,faces,points):
    # Reconstruct each covered full-geometry sample from all six views.
    # A fixed receiver reads the same lamp texel for every candidate.
    for view,(cam,layer) in enumerate(zip(extra,z,strict=True)):
        y,x = np.nonzero(layer)
        require(len(y) and min(y.min(),x.min())>0 and max(y.max(),x.max())<SIDE-1,'clipped body')
        n,f = float(cam[0,3]),float(cam[3,3])
        distance = n*f/(n+layer[y,x].astype(float)*(f-n))
        rays = np.column_stack(((2*x+1)/SIDE-1,(2*y+1)/SIDE-1,np.ones(len(x))))
        world = cam[0,:3]+distance[:,None]*(rays@np.linalg.inv(cam[1:,:3].astype(float)).T)
        for i in points:
            face = faces[i].astype(float)
            u,v,t = face[1:,:3]@(world-face[0,:3]).T
            n,f = face[0,3],face[3,3]
            mask = (t>n)&(t<f)&(abs(u)<t)&(abs(v)<t)
            if not mask.any():
                continue
            depth = t[mask]
            ix = np.minimum(SIDE-1,((u[mask]/depth+1)*(SIDE/2)).astype(int))
            iy = np.minimum(SIDE-1,((v[mask]/depth+1)*(SIDE/2)).astype(int))
            # Hard visibility at one-half axial texel plus one millimetre.
            end = np.maximum(n,depth*(1-1/SIDE)-.001)
            yield view,i,iy*SIDE+ix,n*(f-end)/((f-n)*end)


def compare(ref,out,faces,points):
    rows = Counter()
    for i,(a,b,face) in enumerate(zip(ref,out,faces,strict=True)):
        active = (a>0)|(b>0)
        if not active.any():
            continue
        both = (a>0)&(b>0)
        n,f = float(face[0,3]),float(face[3,3])
        def depth(z):
            return n*f/(n+z[both].astype(float)*(f-n))
        actual,trial = depth(a),depth(b)
        changed = abs(actual-trial)
        counts = dict(union=int(active.sum()),covered=int((a>0).sum()),
                      lost=int(((a>0)&(b==0)).sum()),added=int(((a==0)&(b>0)).sum()),
                      over_20mm=int((changed>.02).sum()))
        rows.update(counts)
        if i in points:
            # For 90 degree point faces, pitch at axial depth d is 2d/N.
            rows['point_union'] += counts['union']
            rows['point_lost'] += counts['lost']
            rows['point_added'] += counts['added']
            rows['point_common'] += len(actual)
            rows['point_over_half_pitch'] += int((changed>actual/SIDE).sum())
    return rows

def render(g,src,v,faces,extra,variants,sample,reference):
    all_faces = np.concatenate((faces,extra))
    gl = tr.Replay(g,src,all_faces,side=SIDE)
    projected = []
    for face in extra:
        d = (sample-face[0,:3])@face[1:,:3].T
        n,f = face[0,3],face[3,3]
        projected.append(np.column_stack((d[:,:2],n*(f-d[:,2])/(f-n),d[:,2])))
    gl.check_projection(sample,np.concatenate((reference,projected)))
    g._put(VERTICES,v)
    arrays,commands,work = [],[],{}
    first = 0
    for name,tri in variants.items():
        cmd,_ = tr.prepare(v,tri,faces)
        cmd[:,2] += first
        work[name] = (sum(c.nbytes for c in commands),len(cmd))
        commands.append(cmd)
        if name=='nonzero':
            # Six full-detail views stay fixed across all simplifications.
            incoming = np.array([[tri.size,len(extra),first,0,len(faces)]],'u4')
            body = (sum(c.nbytes for c in commands),1)
            commands.append(incoming)
        arrays.append(tri)
        first += tri.size
    g._put(INDICES,np.concatenate(arrays))
    g._put(COMMANDS,np.concatenate(commands))
    g.use(gl.cast)
    receivers = gl.depth(body)[len(faces):].copy()
    levels = {k:gl.depth(w)[:len(faces)].copy() for k,w in work.items()}
    for k,z in levels.items():
        require(np.any(z),'empty '+k)
    require(np.all(levels['nonzero']<=levels['complete']),'alpha subset added a nearer surface')
    # Rotate first draw and use independent elapsed queries. Include layer
    # clears and one indirect submission, excluding six receiver views.
    ids = (U*(len(work)*(RUNS+WARM)))()
    gl.queries(len(ids),ids)
    pending = []
    order = list(work)
    for r in range(RUNS+WARM):
        for k in order:
            query = ids[len(pending)]
            g.begin(ELAPSED,query)
            gl.clear(gl.tex,0,0,0,0,SIDE,SIDE,len(faces),0x1902,FLOAT,None)
            g.elements(4,UINT,*work[k],0)
            g.end(ELAPSED)
            pending.append((r,k,query))
        order = order[1:]+order[:1]
    times = defaultdict(list)
    for r,k,q in pending:
        t = C.c_uint64()
        g.timer(q,0x8866,C.byref(t))
        if r>=WARM:
            require(t.value>0,'empty GPU query')
            times[k].append(t.value)
    g._check('proxy timing')
    return levels,receivers,times


def measure(folder,g,src,tick,caches):
    v,tri,nz,parts,faces,sample,reference,meta = geometry(folder,tick)
    extra,points = body_views(folder,tick,v)
    variants = dict(complete=tri,nonzero=tri[nz])
    for mode,goal,name in [('safe',50000,'topology50'),('sloppy',50000,'fast50'),
                           ('sloppy',20000,'fast20'),('mm1',50000,'mm1'),('mm10',50000,'mm10')]:
        reduced,protected,hits,misses = proxy(v,tri,parts,caches[name],mode,goal)
        variants[name] = reduced
        if mode in ('safe','mm1'):
            variants['protect' if mode=='safe' else 'protect_mm1'] = protected
    print(tick,{k:len(t) for k,t in variants.items()},hits,misses,flush=True)
    levels,receivers,times = render(g,src,v,faces,extra,variants,sample,reference)
    rows = {k:compare(levels['nonzero'],a,faces,points) for k,a in levels.items()}
    for name,counts in rows.items():
        counts['triangles'] = len(variants[name])
    for view,i,ids,z in probes(receivers,extra,faces,points):
        expected = levels['nonzero'][i].ravel()[ids]>z
        for name,counts in rows.items():
            samples = levels[name][i].ravel()[ids]>z
            flips = int((samples!=expected).sum())
            counts['body_pairs'] += len(ids)
            counts['flips'] += flips
            if view==0:
                counts['rear_pairs'] += len(ids)
                counts['rear_flips'] += flips
    require(rows['nonzero']['flips']==0 and rows['nonzero']['rear_pairs']>0,'missing rear control')
    return dict(tick=tick,geometry_sha256=meta['geometry_sha256'],faces=len(faces),points=len(points),
                rebuilt=misses,reused=hits,receiver_pixels=int(np.count_nonzero(receivers)),
                rows=rows),times


def run(folder):
    src = tr.shaders()
    totals = defaultdict(Counter)
    samples,timing,caches = [],defaultdict(list),defaultdict(dict)
    witness = json.loads(tr.st.TARGET.read_bytes())['samples']
    with Renderer(SIDE,SIDE) as gpu:
        for record in witness:
            sample,times = measure(folder,gpu,src,record['tick'],caches)
            require(sample['geometry_sha256']==record['geometry_sha256'],'different geometry')
            samples.append(sample)
            for k,counts in sample['rows'].items():
                totals[k].update(counts)
                timing[k].extend(times[k])
    result = dict(spdx='GPL-3.0-or-later',device=gpu.info['device'],gl=gpu.info['gl'],
                  stages={k:sha(s.encode()) for k,s in src.items()},side=SIDE,
                  warmup=WARM,runs_per_pose=RUNS,summary=dict(totals),samples=samples)
    medians = {k:tr.stats(v).tolist() for k,v in timing.items()}
    return result,medians


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    flags = parser.add_mutually_exclusive_group()
    flags.add_argument('--record',action='store_true')
    flags.add_argument('--verify',action='store_true')
    args = parser.parse_args()
    result,times = run(args.folder)
    print(result['summary'],times)
    if args.record:
        result['gpu_ms_median_p95'] = times
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    if args.verify:
        expected = json.loads(TARGET.read_bytes())
        del expected['gpu_ms_median_p95']
        require(result==expected,'proxy replay drift')
