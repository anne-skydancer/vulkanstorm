# SPDX-License-Identifier: GPL-3.0-or-later
"""Move captured poses through a cached lamp. Compare dirty regions to a fresh six-face draw."""
import argparse
import ctypes as C
from itertools import product
import json
from pathlib import Path
from types import SimpleNamespace

import coverage_cache as cc
import coverage_person as body
import coverage_room as room
import numpy as np
from replay import require
from schedule_triangles import assignments

cg, SIDE = cc.cg, cc.SIDE
TARGET = cc.TARGET.with_name('coverage-damage.json')
SCISSOR = 0x0C11


def rectangle(faces, vertices):
    # Clip conservatively against each guarded face. A near crossing can
    # cover a whole face. Never project a corner behind the lamp.
    a,b = vertices.min(0),vertices.max(0)
    corners = np.array(list(product(*zip(a,b))),dtype=float)
    limits = []
    for face in faces:
        x,y,z = face[1:,:3] @ (corners-face[0,:3]).T
        near,far = face[0,3],face[3,3]
        if z.max()<near or z.min()>far or any(np.all(v>z) for v in (x,-x,y,-y)):
            continue
        if z.min()<=near:
            return 0,0,SIDE,SIDE
        limits.extend((np.column_stack((x,y))/z[:,None]+1)*(SIDE/2))
    if not limits:
        return None
    # Sampling happens later. The resolve itself only reads this texel.
    lo = np.maximum(0,np.floor(np.min(limits,0))-1)
    hi = np.minimum(SIDE,np.ceil(np.max(limits,0))+1)
    return tuple(map(int,(*lo,*hi)))


def union(old,new):
    if old is None or new is None:
        return old or new
    return (min(old[0],new[0]),min(old[1],new[1]),max(old[2],new[2]),max(old[3],new[3]))


def poses(folder):
    items = list(assignments(folder))
    require(len(items)==6,'expected six poses')
    for x,(tick,key,bounds,_) in zip(np.linspace(-1.35,1.35,6),items,strict=True):
        centre = (np.array(bounds[:3])+bounds[3:])*.5
        v,tri,_ = body.person(folder,tick,key,centre)
        # Controlled horizontal translation. Preserve the articulated pose.
        v[:,0] += x
        v[:,2] += .001-v[:,2].min()
        yield v,tri


def prepare(g,light,moving):
    # One fixed bar and a second avatar that remains still but belongs
    # to the dynamic layer. Its overlap must survive partial redraws.
    fixed = (np.array([[-2,-.25,.85],[2,.45,.85],[2,.53,.85],[-2,-.17,.85]],'f4'),
             np.array([[0,1,2],[0,2,3]],'u4'))
    neighbour = (moving[2][0]+np.array([.31,.45,0],'f4'),moving[2][1])
    first,base,vertices,indices,commands = 0,0,[],[],[]
    for v,tri in (fixed,neighbour,*moving):
        vertices.append(v)
        indices.append(tri)
        commands.append((tri.size,6,first,base,0))
        first += tri.size
        base += len(v)
    # MDI subsets of the same preloaded mesh stream for every update.
    jobs = []
    def subset(which):
        offset = len(jobs)*20
        jobs.extend(commands[i] for i in which)
        return offset,len(which)
    build = subset([0])
    initial = subset([1])
    old = [None]*6
    steps = []
    for i,mesh in enumerate([*moving,None]):
        new = [rectangle([face],mesh[0]) for face in light.faces] if mesh else [None]*6
        dirty = [union(a,b) for a,b in zip(old,new)]
        rect = None
        for box in dirty:
            rect = union(rect,box)
        patches = np.array([box or (0,0,0,0) for box in dirty],'f4')
        live = [1,i+2] if mesh else [1]
        steps.append((rect,patches,subset(live),subset([0,*live])))
        old = new
    require(all(union(box,None) is None for box in old),'unnecessary idle update')
    cg.upload(g,np.vstack(vertices),np.vstack(indices),np.array(jobs,'u4'))
    return build,initial,steps


def read(gpu):
    out = np.empty((*cc.SHAPE,2),'f2')
    gpu.g.texture_read(gpu.tex,0,cc.RG,cc.HALF,out.nbytes,out.ctypes.data)
    gpu.g._check('full coverage readback')
    return out


def evaluate(g,gpu,reference,raster,light,moving):
    cache = cc.Cache(gpu)
    build,initial,steps = prepare(g,light,moving)
    scissor = g.ctx['fn']('glScissor',None,cg.I,cg.I,cg.I,cg.I)
    gpu.describe(raster,light,0)
    raster.draw(build)
    cache.apply(raster,light,build=True)
    mask = cache.bits()
    require(mask.any(),'empty fixed shadow')
    raster.draw(initial)
    cache.apply(raster,light)
    start = read(gpu)

    def update(rect,work,patches):
        if rect:
            x,y,r,b = rect
            g.enable(SCISSOR)
            scissor(x,y,r-x,b-y)
        try:
            raster.draw(work)
            cache.apply(raster,light,patches=patches)
        finally:
            if rect:
                g.disable(SCISSOR)

    rows = []
    previous = start
    for i,(rect,patches,live,all_jobs) in enumerate(steps,1):
        gpu.describe(raster,light,i)
        g._put(2,patches)
        update(None,live,True)
        partial = read(gpu)
        # A distinct output texture keeps the next partial update honest.
        reference.describe(raster,light,i)
        raster.draw(all_jobs)
        reference.publish(raster)
        oracle = read(reference)
        require(np.array_equal(oracle.view('u2'),partial.view('u2')),f'damage mismatch {i}')
        changed = (partial[...,0]!=previous[...,0])
        x,y,r,b = rect
        require(changed.any() and changed[:,y:b,x:r].sum()==changed.sum(),'lost changed texel')
        area = 0
        for layer,(x0,y0,x1,y1) in enumerate(patches.astype(int)):
            surface = changed[layer]
            require(surface[y0:y1,x0:x1].sum()==surface.sum(),'clipped layer')
            area += int((x1-x0)*(y1-y0))
        rows.append(dict(shared_area=(r-x)*(b-y)*6,layered_area=area,changed=int(changed.sum()),
                         faces=int(changed.any(axis=(1,2)).sum())))
        previous = partial
    require(np.array_equal(previous,start) and np.array_equal(mask,cache.bits()),'exit left residue')
    for i,(rect,_,live,all_jobs) in enumerate(steps,1):
        gpu.describe(raster,light,i)
        update(rect,live,False)
        reference.describe(raster,light,i)
        raster.draw(all_jobs)
        reference.publish(raster)
        require(np.array_equal(read(gpu).view('u2'),read(reference).view('u2')),'scissor mismatch')

    # Preloaded geometry and identical descriptors. Order rotates every
    # cycle. Each cycle includes the exit so both paths begin on a clean map.
    warm,cycles = 6,27
    n = len(steps)
    ids = (cg.U*(3*n*cycles))()
    gpu.gen(len(ids),ids)
    for k in range(cycles):
        for mode in (k%3,(k+1)%3,(k+2)%3):
            for i,(rect,patches,live,_) in enumerate(steps):
                gpu.describe(raster,light,i+1)
                g._put(2,patches)
                g.begin(cg.ELAPSED,ids[(k*3+mode)*n+i])
                update(rect if mode==1 else None,live,mode==2)
                g.end(cg.ELAPSED)
    elapsed = []
    for query in ids[3*n*warm:]:
        ns = C.c_uint64()
        g.timer(query,0x8866,C.byref(ns))
        elapsed.append(ns.value*1.e-6)
    gpu.free(len(ids),ids)
    g._check('damage queries')
    ms = np.array(elapsed).reshape(cycles-warm,3,n).transpose(1,0,2).reshape(3,-1)
    require(np.array_equal(read(gpu),start),'timed exit stale')
    return dict(fixed_builds=1,updates=rows,verified_texels_per_mode=n*mask.size,mismatches=0,
                resolved_fraction={k:sum(row[k+'_area'] for row in rows)/(n*mask.size)
                                   for k in ('shared','layered')},
                timed_updates_per_mode=ms.shape[1],gpu_ms_p50_p95=dict(zip(
                    ['whole','scissor','layered'],np.percentile(ms,[50,95],axis=1).T.tolist())))


def run(folder):
    moving = list(poses(folder))
    src = cc.shaders()
    results = {}
    with cg.Renderer(SIDE,SIDE) as g:
        gpu,reference = cg.Coverage(g,src),cg.Coverage(g,src)
        for name,o in [('above',[.25,-1.4,5.75]),('seam',[1.9,-2.1,3.8])]:
            origin = np.array(o)
            faces,_,_,slopes,z0 = room.projection(origin,12.,-origin[None,:])
            light = SimpleNamespace(faces=faces,slopes=slopes,z0=z0)
            raster = cc.Raster(g,src,faces,8)
            try:
                results[name] = evaluate(g,gpu,reference,raster,light,moving)
            finally:
                raster.close()
    require(max(i['faces'] for i in results['seam']['updates'])>1,'missing cube seam')
    return dict(spdx='GPL-3.0-or-later',device=g.info['device'],gl=g.info['gl'],
                interior=512,guard=16,samples=8,results=results,rects_sha256=cg.sha(src['fillRects'].encode()),
                scope=['Six recorded poses on a synthetic trajectory and exit. A second stationary person stays in the dynamic set.',
                       'Shared scissor clips clear, raster and resolve on all faces. Layered clips only the resolve, separately on each face.',
                       'GPU elapsed includes clear, dynamic draw and cached mask union. Excludes uploads, bounds, pose and lighting.',
                       'Fresh static plus both dynamic casters serve as the independent full-update control.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    result=run(args.folder)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(result)
