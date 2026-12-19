# SPDX-License-Identifier: GPL-3.0-or-later
"""Compose one real avatar with recovered fixed shadows on the recorded room floor."""
import argparse
from collections import Counter
import json
from pathlib import Path
from types import SimpleNamespace

import composite_caster as caster
import coverage_room as room
import coverage_cache as cc
import numpy as np
from replay import require,sha

cg = cc.cg
TARGET = cc.TARGET.with_name('composite-floor.json')
NAMES = ('full','body','composite','preserved')


def meshes(folder,scene,assignment,recipes):
    key,bounds = assignment
    parts = []
    xyz,ids,nz,coverage,digest = caster.st.geometry(folder,scene.tick,key,bounds,
        on_part=lambda p,i,k: parts.append((p,i,k)))
    require(coverage['complete_linked_geometry'] and not coverage['parts_outside_padded_body_bounds'],
            'incomplete camera-follow avatar')
    centre = (np.array(bounds[:3])+bounds[3:])*.5
    local = SimpleNamespace(centre=centre,tick=scene.tick,key=key,v=(xyz-centre).astype('f4'))
    offset = centre-scene.origin
    model = recipes[0].assemble(folder,local,parts)
    solid,detailed = caster.separate(parts)
    safe = recipes[1].assemble(folder,local,solid)
    # This geometric control preserves the original streams of all alpha
    # casters. Like the reference it renders them two-sided and opaque.
    keep = np.concatenate([p.indices.reshape(-1,3)+i for p,i,_ in detailed])
    full = ((xyz-scene.origin).astype('f4'),ids[nz].astype('u4'))
    used,remap = np.unique(keep.ravel(),return_inverse=True)
    full_v,full_i = full
    require(len(full_i)==len(keep)+sum(len(p.indices)//3 for p,i,_ in solid)+
            sum(len(p.indices)//3 for p,i,k in parts if k=='body'),'lost attachment')
    person = (model.v+offset).astype('f4')
    preserved = (np.vstack(((safe.v+offset).astype('f4'),full_v[used])),
                 np.vstack((safe.tri,remap.reshape(-1,3).astype('u4')+np.uint32(len(safe.v)))))
    return dict(full=full,body=(person[:model.body_count],model.tri[:model.body_faces]),
                composite=(person,model.tri),preserved=preserved),digest


def prepare(g,scene,items):
    # All vertex and index streams are resident before the first lamp.
    v,tri,jobs = [scene.v],[scene.indices],[[scene.indices.size,6,0,0,0]]
    base,first = len(scene.v),scene.indices.size
    for name in NAMES:
        points,faces = items[name]
        v.append(points)
        tri.append(faces)
        jobs.append([faces.size,6,first,base,0])
        base += len(points)
        first += faces.size
    jobs += [jobs[0],jobs[NAMES.index('composite')+1]]
    cg.upload(g,np.vstack(v),np.vstack(tri),np.array(jobs,'u4'))


def trial(gpu,scene,light):
    r = cc.Raster(gpu.g,gpu.src,light.faces,8)
    cache = cc.Cache(gpu)
    try:
        # Owner, static content, projected ground and sample order all
        # stay fixed until the last current caster has consumed this mask.
        gpu.describe(r,light,0)
        r.draw((0,1))
        cache.apply(r,light,build=True)
        values = {}
        for j,name in enumerate(('fixed',*NAMES)):
            gpu.describe(r,light,j+1)
            r.draw((20*j,1 if j else 0))
            cache.apply(r,light)
            visibility = gpu.evaluate(light.points,4)[:,1]
            require(visibility.min()>=0 and visibility.max()<=1,'invalid floor response')
            values[name] = visibility.copy()
        gpu.describe(r,light,8)
        r.draw((20*(len(NAMES)+1),2))
        gpu.publish(r)
        require(np.array_equal(gpu.evaluate(light.points,4)[:,1],values['composite']),
                'cached composition changed floor visibility')
        return values
    finally:
        r.close()


def scores(values):
    base = values['fixed']
    reference = base-values['full']
    result = {}
    for key in NAMES:
        diff = base-values[key]
        require(diff.min()>=-1.e-6,'avatar brightened a stationary shadow')
        delta = abs(diff-reference)
        result[key] = Counter(blocked=int((diff>.5).sum()),
            difference_sum=float(delta.sum(dtype=float)),large=int((delta>.5).sum()),
            contribution=float(diff.sum(dtype=float)),intersection=int(((diff>.5)&(reference>.5)).sum()),
            union=int(((diff>.5)|(reference>.5)).sum()))
    return result


def summarize(rows):
    return {name:dict(counts,iou_pct=round(100*counts['intersection']/max(1,counts['union']),3))
            for name,counts in rows.items()}


def run(folder,private):
    assignment = {t:(key,bb) for t,key,bb,_ in caster.st.assignments(folder)}
    src = cc.shaders()
    recipes = caster.Recipes(),caster.Recipes()
    records = []
    totals = {k:Counter() for k in NAMES}
    for scene in room.scenes(folder):
        items,digest = meshes(folder,scene,assignment[scene.tick],recipes)
        rows = {k:Counter() for k in NAMES}
        pairs,best,active = 0,0,0
        with cg.Renderer(cg.SIDE,cg.SIDE) as g:
            gpu = cg.Coverage(g,src)
            prepare(g,scene,items)
            for lamp in scene.lights:
                values = trial(gpu,scene,lamp)
                counts = scores(values)
                pairs += len(lamp.points)
                for name,row in counts.items():
                    rows[name].update(row)
                    totals[name].update(row)
                n = counts['full']['blocked']
                active += int(n>0)
                if private and n>best:
                    best = n
                    fields = {}
                    for k,v in values.items():
                        m = np.zeros_like(lamp.valid,dtype='f4')
                        m[lamp.valid] = v
                        fields[k] = m
                    private.mkdir(exist_ok=True,parents=True)
                    np.savez_compressed(private/f'floor-{scene.tick}.npz',valid=lamp.valid,**fields)
        records.append(dict(tick=scene.tick,source=digest,pairs=pairs,lamps=len(scene.lights),
                       contributing=active,triangles={k:len(i) for k,(v,i) in items.items()},
                       scores=summarize(rows)))
        print(scene.tick,pairs,active,summarize(rows),flush=True)
    require(sum(r['pairs'] for r in records)==5221386 and totals['full']['blocked']>0,
            'empty floor control')
    return dict(spdx='GPL-3.0-or-later',device=g.info['device'],gl=g.info['gl'],
                interior=512,guard=16,samples=8,reads=4,records=records,summary=summarize(totals),
                glsl_sha256={k:sha(src[k].encode()) for k in ('cast','storeFixed','combinePose','fourReads')},
                scope=['One captured moving subject added to the recovered stationary room in the same coordinate system.',
                       'Each recorded lamp builds one fixed mask, shared across the four variants within its recording.',
                       'All nonzero base alpha is opaque. Preserved keeps non-solid geometry intact. No texture transparency simulation.',
                       'Compare additional occlusion beyond the stationary shadow. IoU threshold is a loss of more than half of incident light.',
                       'Every filtered composite sample must match a monolithic fresh depth pass.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--private',type=Path)
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    result=run(args.folder,args.private)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(result['summary'])
