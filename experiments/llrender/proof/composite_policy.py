# SPDX-License-Identifier: GPL-3.0-or-later
"""One mixed solid and cutout caster. Other materials retain their original draw ownership."""
import argparse
from collections import Counter
import ctypes as C
import json
from pathlib import Path

import composite_caster as caster
import composite_cutout as cutout
import composite_gpu
import composite_mask as mask
import numpy as np
from replay import require,sha
from room import Surface

cg = composite_gpu.cg
TARGET = cutout.TARGET.with_name('composite-policy.json')
SOLID = Surface((1.,)*4,(0.,)*3,0.,1.,0,0,.5)


class Plan(caster.Recipes):
    """Own only reduced topology. Never keep a prior transform, material or posed vertex."""
    def __init__(self):
        # The safe reducer can exceed its 5,000 target. Preserve the entire
        # original cutout owner if the remaining capacity would be exceeded.
        super().__init__(caster.BUDGET+6000)
        self.solid = caster.Recipes()
        self.cards = {}

    def prepare(self,parts,stats):
        opaque,other = caster.separate(parts)
        prepared = self.solid.prepare(opaque,stats)
        total = sum(len(p.indices)//3 for p,i,k in other if caster.route(p.material)=='cutout')
        remaining = self.budget-sum(len(t.indices) for _,_,t,_ in prepared)
        for p,offset,kind in other:
            if caster.route(p.material)!='cutout':
                continue
            key = (caster.identity(p),total)
            if key not in self.cards:
                self.cards[key] = cutout.preserve_cards(p,total,5000)
                stats['cards_built'] += 1
            else:
                stats['cards_reused'] += 1
            piece = self.cards[key]
            if len(piece.indices)>remaining:
                continue
            remaining -= len(piece.indices)
            prepared.append((p,offset,piece,((p.key,p.face,p.material),)))
        return prepared

    def build(self,folder,scene,parts):
        mesh = self.assemble(folder,scene,parts)
        ids = np.zeros(len(mesh.v),'u4')
        materials = [SOLID]
        covered = set()
        for r in mesh.ranges:
            for obj,face,m in r.owners:
                require((obj,face) not in covered,'duplicate attachment owner')
                covered.add((obj,face))
                policy = caster.route(m)
                require(policy in ('solid','cutout'),'unresolved material in reduced caster')
                if policy=='cutout':
                    require(len(r.owners)==1,'mask shared across unrelated materials')
                    ids[r.first_vertex:r.first_vertex+r.vertex_count] = len(materials)
                    materials.append(m)
        selected,detailed = [],[]
        for p,offset,kind in parts:
            if kind=='body' or (p.key,p.face) in covered:
                selected.append((p,offset,kind))
            elif caster.route(p.material)!='invisible':
                detailed.append((p,offset,kind))
        return mesh,ids,materials,selected,detailed


def full_stream(scene,parts):
    xyz,indices,uv,ids,mats = [],[],[],[],[SOLID]
    start = 0
    for p,offset,kind in parts:
        n = len(p.vertices)
        xyz.append(scene.v[offset:offset+n])
        indices.append(p.indices.reshape(-1,3)+np.uint32(start))
        uv.append(p.vertices['uv'])
        masked = caster.route(p.material)=='cutout'
        ids.append(np.full(n,len(mats) if masked else 0,'u4'))
        if masked:
            mats.append(p.material)
        start += n
    return np.vstack(xyz),np.vstack(indices),np.vstack(uv),np.concatenate(ids),mats


def render(gpu,scene,stream,resident):
    fields,times = [],[]
    batch = mask.stage(gpu.g,*stream,resident=resident)

    def measure(raster,work):
        g = gpu.g
        ids = (cg.U*22)()
        gpu.gen(len(ids),ids)
        for q in ids:
            g.begin(cg.ELAPSED,q)
            raster.draw(work)
            g.end(cg.ELAPSED)
        ns = C.c_uint64()
        for q in ids[6:]:
            g.timer(q,0x8866,C.byref(ns))
            times.append(ns.value*1.e-6)
        gpu.free(len(ids),ids)

    for lamp in scene.lights:
        where = lamp.valid&lamp.in_range
        if not where.any():
            continue
        r = cg.cr.Raster(gpu.g,gpu.src,lamp.faces,8)
        try:
            gpu.describe(r,lamp,scene.tick)
            mask.issue(r,batch,measure)
            gpu.publish(r)
            value = gpu.evaluate(lamp.points,4)[:,1]
            require(value.min()>=0 and value.max()<=1,'invalid visibility')
            fields.append(value[lamp.in_range[lamp.valid]])
        finally:
            r.close()
    return np.concatenate(fields),np.percentile(times,[50,95]).tolist()


def run(folder):
    scene,parts = cutout.recording(folder)
    plan = Plan()
    mesh,ids,mats,selected,detail = plan.build(folder,scene,parts)
    require(len(mats)==8 and detail,'expected independent mask and detailed material paths')
    # Reuse the same topology with current owners. This cache test makes
    # no assumptions about GL buffer allocation or the live pose.
    second = plan.build(folder,scene,parts)[0]
    require(second.stats['cards_reused']==7 and not second.stats['built'] and
            np.array_equal(mesh.tri,second.tri) and np.array_equal(mesh.inputs,second.inputs),
            'topology cache drift')
    remaining = Counter()
    for p,_,_ in detail:
        remaining[caster.route(p.material)] += len(p.indices)//3
    full = full_stream(scene,selected)
    require(len(full[1])+sum(remaining.values())==len(scene.indices),'lost coverage owner')
    src = {**composite_gpu.shaders(),**mask.stages()}
    with cg.Renderer(cg.SIDE,cg.SIDE) as g:
        controls = mask.controls(g,src)
        gpu = cg.Coverage(g,src)
        producer = composite_gpu.Producer(gpu)
        reference,t0 = render(gpu,scene,full,False)
        error = producer.pose(mesh)
        result,t1 = render(gpu,scene,(mesh.v,mesh.tri,mesh.uv,ids,mats),True)
        require(producer.count==1 and len(result)==len(reference)==424813,'incomplete receiver stream')
    a,b = reference<.5,result<.5
    delta = abs(reference-result)
    return dict(spdx='GPL-3.0-or-later',device=g.info['device'],gl=g.info['gl'],
                interior=512,guard=16,samples=8,reads=4,pose_count=producer.count,
                glsl_sha256={k:sha(src[k].encode()) for k in ('poseOnce','maskVertex','maskPixel','fourReads')},
                controls=controls,pose_error_m=error,triangles=[len(full[1]),len(mesh.tri)],
                mask_owners=len(mats)-1,retained_detail=remaining,raster_gpu_ms_p50_p95=dict(full=t0,compact=t1),
                retained_total=len(mesh.tri)+sum(remaining.values()),pairs=len(a),
                blocked=int(a.sum()),predicted=int(b.sum()),iou_pct=round(100*(a&b).sum()/(a|b).sum(),3),
                large=int((delta>.5).sum()),mae=float(delta.mean(dtype=float)),
                scope=['Final captured pose. Full and compact body, solid attachments and seven known cutout owners.',
                       'A single Slang position pass feeds all tested lamps. Sample-qualified UV evaluation uses captured 64-square textures.',
                       'Blends and unknown surfaces keep original draw ranges. Excluded from both compared streams, not drawn as solids.',
                       'Raster only, six faces with no face culling, 6 warmups and 16 measurements per lamp. Positions, indices, materials and swatches staged once before the lamp loop.',
                       'A real consumer must complete those separate paths before using a composite for lighting.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    result=run(args.folder)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(result)
