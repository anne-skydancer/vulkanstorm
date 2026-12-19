# SPDX-License-Identifier: GPL-3.0-or-later
"""An interval for missing material data and a shared cutout and blend on actual hair cards."""
import argparse
import ctypes as C
import json
from pathlib import Path

import composite_caster as caster
import composite_bounds as bounds
import composite_interval as ci
import composite_policy as policy
import numpy as np
from replay import require,sha

cg = ci.cg
TARGET = policy.TARGET.with_name('composite-opacity.json')
MODE = dict(solid=0,transmission=1,cutout=2,unresolved=3)


def key(p):
    return p.key,p.face


def equivalent(p):
    # A match must be exact within the current packet. Nothing in the key
    # licenses reuse across frames with a missing or changed texture.
    m = p.material
    return (caster.identity(p),p.palette.tobytes(),m.texture,m.uv,m.base,m.pbr,
            m.pixels.tobytes() if m.pixels is not None else None)


def original(scene,parts):
    xyz,indices,uv,ids,mats = [],[],[],[],[]
    base = 0
    for p,offset,k in parts:
        mode = 0 if k=='body' else MODE[caster.route(p.material)]
        n = len(p.vertices)
        xyz.append(scene.v[offset:offset+n])
        indices.append(p.indices.reshape(-1,3)+np.uint32(base))
        uv.append(p.vertices['uv'])
        ids.append(np.full(n,len(mats),'u4'))
        mats.append((mode,p.material))
        base += n
    return np.vstack(xyz),np.vstack(indices),np.vstack(uv),np.concatenate(ids),mats


class BoundPlan(caster.Recipes):
    """Retain unresolved parts intact to bound their possible influence."""
    def __init__(self,skip=False):
        # The compact solid and cutout budget stays in Plan. Account for all
        # retained sources separately, even when none of them can be sampled.
        super().__init__(0)
        self.plan = policy.Plan()
        self.skip = skip

    def prepare(self,parts,stats):
        chosen = self.plan.prepare(parts,stats)
        self.budget = self.plan.budget
        remaining = {key(p):(p,offset,k) for p,offset,k in parts if k!='body'}
        require(len(remaining)==sum(k!='body' for p,i,k in parts),'owner key collision')
        pairs = {}
        for p,i,k in remaining.values():
            if caster.route(p.material)=='transmission':
                pairs.setdefault(equivalent(p),[]).append(p)
        paired = set()
        for p,offset,piece,owners in chosen:
            for obj,face,m in owners:
                remaining.pop((obj,face))
            if caster.route(p.material)=='cutout':
                twin = pairs.get(equivalent(p),[])
                require(len(twin)==1 and key(twin[0]) in remaining,'ambiguous hair pairing')
                remaining.pop(key(twin[0]))
                paired.add(key(p))
                stats['shared_pair_input'] += len(p.indices)//3
        self.paired = paired
        for p,offset,k in remaining.values():
            m = p.material
            mode = caster.route(m)
            n = len(p.indices)//3
            if mode=='transmission':
                require(m.pixels is not None,'expected measured alpha')
                alpha = m.pixels[:,:,3]
                if not alpha.any():
                    stats['zero_swatch'] += n
                    continue
                require(np.all(alpha==255) and m.base[3]==1,'unexpected second hair material')
            else:
                require(mode=='unresolved','unexpected detailed owner')
                if self.skip:
                    continue
            stats[mode+'_full'] += n
            subset,remap = np.unique(p.indices.ravel(),return_inverse=True)
            self.budget += n
            chosen.append((p,offset,caster.Piece(subset,remap.reshape(-1,3).astype('u4')),
                           ((p.key,p.face,m),)))
        return chosen

    def stream(self,folder,scene,parts):
        mesh = self.assemble(folder,scene,parts)
        ids = np.zeros(len(mesh.v),'u4')
        mats = [(0,policy.SOLID)]
        for r in mesh.ranges:
            obj,face,m = r.owners[0]
            mode = 4 if (obj,face) in self.paired else MODE[caster.route(m)]
            require(mode==0 or len(r.owners)==1,'lost alpha surface')
            ids[r.first_vertex:r.first_vertex+r.vertex_count] = len(mats)
            mats.append((mode,m))
        require(len(self.paired)==7 and len({m.texture for mode,m in mats if mode==4})==1,
                'the minimum model assumes one variable hair texture')
        return (mesh.v,mesh.tri,mesh.uv,ids,mats),mesh


def render(device,scene,batch,product,timed,boxes=None):
    gpu = device.gpu
    g = gpu.g
    values,times,cpu = [],[],[]
    def measure(r,work):
        if not timed:
            device.draw(r,work,product)
            return
        ids = (cg.U*22)()
        gpu.gen(len(ids),ids)
        for q in ids:
            g.begin(cg.ELAPSED,q)
            device.draw(r,work,product)
            g.end(cg.ELAPSED)
        ns = C.c_uint64()
        for q in ids[6:]:
            g.timer(q,0x8866,C.byref(ns))
            times.append(ns.value*1.e-6)
        gpu.free(len(ids),ids)
    for lamp in scene.lights:
        valid = lamp.in_range[lamp.valid]
        if not valid.any():
            continue
        r = device.raster(lamp.faces)
        try:
            gpu.describe(r,lamp,scene.tick)
            ci.mask.issue(r,batch,measure)
            q = np.ascontiguousarray(lamp.points[valid])
            records = ci.inputs(len(q))
            if boxes is not None:
                skip,ms = bounds.excluded(lamp,q,boxes)
                cpu.append(ms)
                records[skip,2] = 0
            routed = device.evaluate(q,records)
            best = device.evaluate(q,original=True)
            known = routed[:,1]==0
            require(np.array_equal(routed[:,1]<0,records[:,2]==0) and
                    (best>=0).all() and (best<=1).all(),
                    'invalid recorded plane')
            require(np.array_equal(best[known],routed[known,0]) and
                    (routed[~known,0]==.3125).all(),'incorrect receiver routing')
            values.append(np.column_stack((best,routed[:,1])))
        finally:
            r.close()
    return np.vstack(values),np.percentile(times,[50,95]).tolist() if times else None,cpu


def scores(ref,test):
    a,b = ref<.5,test<.5
    return dict(pairs=len(a),reference=int(a.sum()),compact=int(b.sum()),
                iou_pct=round(100*(a&b).sum()/max(1,(a|b).sum()),3),
                large=int((abs(test-ref)>.5).sum()),mae=float(abs(test-ref).mean(dtype=float)))


def run(folder):
    scene,parts = policy.cutout.recording(folder)
    visible = [(p,i,k) for p,i,k in parts if k=='body' or caster.route(p.material)!='invisible']
    full = original(scene,visible)
    require(len(full[1])==len(scene.indices),'lost original faces')
    compact,mesh = BoundPlan().stream(folder,scene,visible)
    fast,short = BoundPlan(skip=True).stream(folder,scene,visible)
    assets = bounds.bind_boxes(visible)
    boxes = bounds.pose(assets,scene)
    mask_count = mesh.stats['shared_pair_input']
    data = json.loads(policy.TARGET.read_bytes())
    totals = dict(omitted_zero=mesh.stats['zero_swatch'],paired=mask_count,
                  opaque_swatch=mesh.stats['transmission_full'],unknown=mesh.stats['unresolved_full'])
    require(sum(totals.values())+data['triangles'][0]==len(full[1]) and
            len(mesh.tri)==data['triangles'][1]+totals['opaque_swatch']+totals['unknown'],
            'owner accounting mismatch')
    require(len(short.tri)==len(mesh.tri)-totals['unknown'],'unresolved overlap')
    src = ci.shaders()
    with cg.Renderer(ci.SIZE,ci.SIZE) as g:
        gpu = cg.Coverage(g,src)
        device = ci.Interval(gpu)
        controls = ci.controls(device)
        producer = ci.composite_gpu.Producer(gpu)
        answers,ms = {},{}
        for label,stream,posed in [('full',full,None),('compact',compact,mesh),('bounds',fast,short)]:
            if posed is not None:
                error = producer.pose(posed)
            batch = ci.mask.stage(g,*stream,resident=posed is not None,encoder=ci.encode)
            for product in ([False] if label=='bounds' else [True,False]):
                name = label+('_product' if product else '_minimum')
                answers[name],intervals,cpu = render(device,scene,batch,product,not product,
                                                     boxes if label=='bounds' else None)
                if intervals:
                    ms[label] = intervals
    require(producer.count==2,'expected one pose pass per alternative')
    observations = {}
    for model in ['product','minimum']:
        ref = answers['full_'+model]
        reduced = answers['compact_'+model]
        require(len(ref)==len(reduced)==424813,'incomplete receivers')
        both = (ref[:,1]==0)&(reduced[:,1]==0)
        uncertain = reduced[:,1]!=0
        # Upper endpoint treats every unresolved texel as clear, for diagnostics
        # only. The receiver actually selects the detailed path when uncertain.
        observations[model] = dict(
            resolved_both=scores(ref[both,0],reduced[both,0]),
            upper_endpoint=scores(ref[:,0],reduced[:,0]),
            full_uncertain=int((ref[:,1]!=0).sum()),compact_uncertain=int(uncertain.sum()),
            reference_only=int(((ref[:,1]!=0)&~uncertain).sum()),
            above_half_uncertainty=int((reduced[:,1]>1.5).sum()),
            fixed_filter_equal_on_accepted=True)
    lo,hi = answers['full_product'][:,0],answers['full_minimum'][:,0]
    require((lo<=hi+1.e-5).all(),'product brighter than minimum')
    fast_result = answers['bounds_minimum']
    accepted = fast_result[:,1]==0
    require(np.array_equal(fast_result[:,0],reduced[:,0]),'bounds changed known coverage')
    require((both[accepted]).all(),'bounds missed an unresolved contribution')
    broad = dict(parts=len(assets),joint_boxes=sum(len(a[2]) for a in assets),
                 fallback=int((~accepted).sum()),escaped=int((~both&accepted).sum()),
                 excluded_reference_shadow=int((~accepted&(hi<.5)).sum()),
                 accepted=scores(hi[accepted],fast_result[accepted,0]),
                 python_bounds_ms_p50_p95=np.percentile(cpu,[50,95]).tolist())
    return dict(spdx='GPL-3.0-or-later',device=g.info['device'],gl=g.info['gl'],
                interior=512,guard=16,samples=8,reads=4,pose_passes_per_variant=producer.count//2,
                glsl_sha256={k:sha(src[k].encode()) for k in ('poseOnce','maskVertex','groundDepth',
                             'opacityPixel','sumInterval','routedGround','fourReads')},
                controls=controls,short_pose_error_m=error,triangles=[len(full[1]),len(mesh.tri)],bounds=broad,
                known_triangles=len(mesh.tri)-totals['unknown'],retained=totals,
                observations=observations,model_change=scores(lo,hi),gpu_ms_p50_p95=ms,
                scope=['One captured outfit and 14 lamps. Eight physical samples, 512 interiors. Scalar transmission.',
                       'Full draws independent original owners. Compact coalesces seven exact cutout and blend pairs.',
                       'Unknown owners keep exact geometry and draw both endpoints simultaneously. No temporal substitutions.',
                       'The receiver uses one four-read decision. Uncertain queries preserve a sentinel for existing detailed visibility.',
                       'The separate diagnostic upper endpoint runs original fourReads. It is never a fallback.',
                       'Minimum assumes one variable hair stack. Product tests the effect of independent layers, including duplicates.',
                       'Bounds excludes projected unknown owners from receiver selection and never draws them into the map.',
                       'CPU bounds timing covers per-lamp projection and query exclusion only. GPU times exclude this cost.',
                       'GPU queries include receiver depth prefill, interval raster and resolve. Six warmups and 16 measures per lamp.',
                       'Exclude poses, uploads, query lookup and full fallback. No static scene, tint or live viewer in these timings.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    result = run(args.folder)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(result)
