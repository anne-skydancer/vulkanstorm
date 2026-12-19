# SPDX-License-Identifier: GPL-3.0-or-later
"""Isolate the seven recovered alpha-tested attachment surfaces under recorded point lamps."""
import argparse
from collections import Counter
import json
from pathlib import Path

import composite_caster as caster
import composite_mask as mask
import coverage_avatar as av
import numpy as np
from replay import require,sha
from proxy_reduce import simplify

cg = av.cg
TARGET = av.TARGET.with_name('composite-cutout.json')


def recording(folder):
    # One pose has both measured texels and a mask policy. Isolate that
    # surface. A coincident blended material belongs to another path.
    motion = av.motion
    tick,key,bounds,_ = list(caster.st.assignments(folder))[-1]
    require(tick==17,'unexpected last pose')
    parts = []
    scene = motion.recover(folder,tick,key,bounds,
        json.loads(motion.rpt.TARGET.read_bytes())['poses'][-1],
        json.loads(motion.rpt.TARGET.with_name('split-shadow.json').read_bytes())['poses'][-1],
        on_part=lambda p,i,k: parts.append((p,i,k)))
    return scene,parts


def preserve_cards(p,total,goal):
    t = p.indices.reshape(-1,3)
    reduced,_ = simplify(p.vertices['position'],t,[len(t)],max(1,round(goal*len(t)/total)),'safe')
    ids,index = np.unique(reduced.ravel(),return_inverse=True)
    return caster.Piece(ids,index.reshape(-1,3).astype('u4'))


def subject(folder):
    scene,parts = recording(folder)
    model = caster.Recipes().assemble(folder,scene,parts)
    material = []
    # Rebuild independent streams per owner only in this test. The actual
    # position buffer is shared. Each surface has its own UV and material.
    ownership = {(p.key,p.face):(p,i) for p,i,k in parts if k!='body' and p.material.base[3]}
    require(sum(len(r.owners) for r in model.ranges)==len(ownership),'lost material owner')
    original,compact,bind = [],[],[]
    for r in model.ranges:
        for obj,face,m in r.owners:
            p,offset = ownership.pop((obj,face))
            require(p.material is m,'incorrect material owner')
            if caster.route(m)!='cutout':
                continue
            require(m.pixels is not None,'missing sample texture')
            v = slice(r.first_vertex,r.first_vertex+r.vertex_count)
            f = slice(r.first_triangle,r.first_triangle+r.triangle_count)
            material.append(m)
            bind.append(p)
            original.append((scene.v[offset:offset+len(p.vertices)],p.indices.reshape(-1,3),p.vertices['uv']))
            compact.append((model.v[v],model.tri[f]-np.uint32(r.first_vertex),model.uv[v]))
    require(not ownership and len(material)==7,'incomplete mask coverage')
    def pack(rows):
        xyz,indices,uv,ids = [],[],[],[]
        base = 0
        for n,(v,t,u) in enumerate(rows):
            require(t.max()<len(v) and len(v)==len(u),'mask range escaped')
            xyz.append(v)
            indices.append(t+np.uint32(base))
            uv.append(u)
            ids.append(np.full(len(v),n,'u4'))
            base += len(v)
        return np.vstack(xyz),np.vstack(indices),np.vstack(uv),np.concatenate(ids),material
    alternatives = {}
    # Keep original cards separate at folds and discontinuities. Sloppy
    # spatial clustering can connect two nearby but unrelated UV islands.
    for goal in (1000,2500,5000,10000):
        alt = []
        total = sum(len(t) for _,t,_ in original)
        for p,(v,t,u) in zip(bind,original,strict=True):
            part = preserve_cards(p,total,goal)
            alt.append((v[part.subset],part.indices,u[part.subset]))
        alternatives['cards_'+str(goal)] = pack(alt)
    return scene,pack(original),pack(compact),alternatives


def draw(gpu,r,lamp,data,version,cutout):
    v,t,uv,ids,materials = data
    gpu.describe(r,lamp,version)
    if cutout:
        mask.draw(r,v,t,uv,ids,materials)
    else:
        r.draw(cg.upload(gpu.g,v,t))
    gpu.publish(r)
    result = gpu.evaluate(lamp.points,4)[:,1]
    require(result.min()>=0 and result.max()<=1,'invalid visibility')
    out = np.ones_like(lamp.valid,dtype='f4')
    out[lamp.valid] = result
    return out


def run(folder,private):
    scene,original,compact,alternatives = subject(folder)
    src = mask.shaders()
    sums = Counter()
    best = 0
    with cg.Renderer(cg.SIDE,cg.SIDE) as g:
        gpu = cg.Coverage(g,src)
        for lamp in scene.lights:
            where = lamp.valid&lamp.in_range
            if not where.any():
                continue
            r = cg.cr.Raster(g,src,lamp.faces,8)
            try:
                fields = {k:draw(gpu,r,lamp,data,i,cutout) for i,(k,data,cutout) in enumerate([
                    ('solid',original,False),('reference',original,True),('compact',compact,True),
                    ('compact_solid',compact,False),
                    *((name,data,True) for name,data in alternatives.items())],1)}
            finally:
                r.close()
            for a,b in [('solid','reference'),('compact_solid','compact')]:
                require((fields[a][where]<=fields[b][where]+1.e-6).all(),'alpha darkened silhouette')
            goal = fields['reference']
            sums.update(samples=int(where.sum()),lamps=1)
            for k,field in fields.items():
                delta = abs(field-goal)
                sums[k+'_loss'] += float((1-field[where]).sum(dtype=float))
                sums[k+'_absolute'] += float(delta[where].sum(dtype=float))
                sums[k+'_large'] += int((where&(delta>.5)).sum())
                sums[k+'_union'] += int((where&((field<.5)|(goal<.5))).sum())
                sums[k+'_intersection'] += int((where&(field<.5)&(goal<.5)).sum())
            mass = float((1-goal[where]).sum())
            if private and mass>best:
                best = mass
                private.mkdir(exist_ok=True,parents=True)
                np.savez_compressed(private/'mask.npz',valid=where,**fields)
    require(sums['solid_loss']>sums['reference_loss']>0 and
            sums['compact_solid_loss']>sums['compact_loss']>0,'empty mask control')
    return dict(spdx='GPL-3.0-or-later',device=g.info['device'],gl=g.info['gl'],
                interior=512,guard=16,samples=8,reads=4,triangles=[len(original[1]),len(compact[1])],
                alternatives={name:len(data[1]) for name,data in alternatives.items()},
                owners=len(original[-1]),cutoffs=sorted(set(m.cutoff for m in original[-1])),
                scores=sums,glsl_sha256={k:sha(s.encode()) for k,s in src.items()},
                scope=['Recovered mask surfaces in the final pose only. Two-sided cutout over captured 64-square swatches.',
                       'Compare original and simplified alpha-tested surfaces and both opaque controls, in the recorded spherical light range.',
                       'Excludes coincident blends and all other objects. Not a complete hair or transmission reference.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--private',type=Path)
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    result=run(args.folder,args.private)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(result['triangles'],result['scores'])
