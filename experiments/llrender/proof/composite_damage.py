# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify cached 8x coverage and four-read ground shadows across composite avatar changes."""
import argparse
import json
from pathlib import Path
from types import SimpleNamespace

import coverage_damage as damage
import numpy as np
from replay import require, sha

cg, SIDE = damage.cg, damage.SIDE
TARGET = damage.TARGET.with_name('composite-damage.json')
GUARD = (SIDE-damage.room.CORE)//2


def load(folder):
    poses = []
    for tick in range(12,18):
        with np.load(folder/f'comp-{tick}.npz', allow_pickle=False) as data:
            v, tri = data['v'], data['tri']
            n, m = int(data['body_count']), int(data['body_faces'])
            ground = float(data['ground'])
        require(v.shape==(len(v),3) and tri.shape==(len(tri),3) and
                v.dtype==np.float32 and tri.dtype==np.uint32 and
                np.isfinite(v).all() and np.isfinite(ground), 'invalid composite mesh')
        require(0<n<len(v) and 0<m<len(tri) and tri[:m].max()<n<=tri[m:].min()
                and tri.max()<len(v), 'body and attachments must be independently drawable')
        v[:,2] -= ground
        poses.append(SimpleNamespace(tick=tick, v=v, tri=tri, body_count=n, body_faces=m))
    return poses


def trajectory(poses, light):
    # Keep body geometry and placement identical during membership and
    # appearance changes. Each nominal pose also appears with its full outfit.
    def place(i, *, body=False, resize=False, delta=(0.,0.,0.)):
        p = poses[i]
        v = p.v.copy()
        if resize:
            v[p.body_count:,:2] *= 1.18
        v[:,0] += -1.35+.54*i
        v += np.array(delta,'f4')
        if body:
            return v[:p.body_count],p.tri[:p.body_faces]
        return v,p.tri

    # The third mesh supplies coverage_damage.prepare's second, stationary
    # dynamic caster. Move a copy close enough to test actual sample overlap.
    v,tri = place(5)
    v += light.faces[0,0,:3] - .5*(v.min(0)+v.max(0))
    require(all(damage.rectangle([face],v)==(0,0,SIDE,SIDE) for face in light.faces),
            'teleport must cross the six near planes')
    return dict(arrive=place(0,body=True), attach=place(0), pose13=place(1),
                resize=place(1,resize=True), pose14=place(2),
                overlap=place(1,delta=(.40,.45,0.)), pose15=place(3),
                pose16=place(4), pose17=place(5), detach=place(5,body=True),
                reattach=place(5), near_crossing=(v,tri), return_to_floor=place(2))


def queries(light):
    # One fractional-offset receiver per interior texel where the biased
    # ground plane lies between the clip planes. Include every side face.
    y,x = np.mgrid[GUARD:SIDE-GUARD,GUARD:SIDE-GUARD].astype('f4')
    x += .25
    y -= .25
    rows = []
    for layer,(sx,sy) in enumerate(light.slopes):
        z = light.z0[layer] + (x*sx+y*sy)
        keep = (z>0)&(z<=1)
        if keep.any():
            rows.append(np.column_stack((x[keep],y[keep],z[keep],np.full(keep.sum(),layer,'f4'))))
    require(len(rows)==5,'expected the ground and all four sloping cube faces')
    return np.vstack(rows)


class Reference(cg.Coverage):
    """Augment the existing fresh-raster checks without touching timed updates."""
    def __init__(self, candidate, light, names):
        super().__init__(candidate.g,candidate.src)
        self.candidate = candidate
        self.points = queries(light)
        self.comparisons = 0
        self.names = names
        self.previous = None
        self.changed = {}
        self.revisit = {}

    def publish(self, raster):
        super().publish(raster)
        # Both descriptors use the same plane and pose. The two physical
        # RG16F textures and their page tables remain separate.
        truth = self.evaluate(self.points,4)
        actual = self.candidate.evaluate(self.points,4)
        require(truth.min()>=0 and truth.max()<=1 and truth[:,0].min()<.5,
                'missing or invalid filtered shadow')
        require(np.array_equal(truth.view('u4'),actual.view('u4')),
                f'four-read mismatch at update {self.comparisons}')
        name = self.names[self.comparisons%len(self.names)]
        if name in ('pose14','pose17'):
            self.revisit[name] = actual
        elif name in ('return_to_floor','reattach'):
            prior = self.revisit['pose14' if name=='return_to_floor' else 'pose17']
            require(np.array_equal(actual,prior), 'failed to restore a previous pose')
        if self.previous is not None and name!='arrive':
            n = int(np.count_nonzero(actual[:,1]!=self.previous[:,1]))
            require(n>0 and self.changed.setdefault(name,n)==n,'filtered update did not repeat')
        self.previous = actual
        self.comparisons += 1


def overlap(gpu, raster, light, sequence):
    # Inspect the resident MDI commands independently. The neighbour is
    # first, followed by the moving caster. More than eight blocked samples
    # combined implies they must share at least one physical sample.
    _,initial,steps = damage.prepare(gpu.g,light,list(sequence.values()))
    live = steps[list(sequence).index('overlap')][2]
    require(initial[1]==1 and live[1]==2, 'expected a pair of dynamic casters')
    def draw(work):
        gpu.describe(raster,light,0)
        raster.draw(work)
        gpu.publish(raster)
        return damage.read(gpu)[...,0]
    a = draw(initial)
    b = draw((live[0]+20,1))
    shared = int(np.maximum(0,(a+b-1)*8).sum(dtype=np.float64))
    require(shared>0,'overlap control failed')
    return shared


def trial(g, src, light, poses):
    sequence = trajectory(poses,light)
    names = [*sequence,'remove']
    gpu = cg.Coverage(g,src)
    ref = Reference(gpu,light,names)
    raster = damage.cc.Raster(g,src,light.faces,8)
    try:
        shared = overlap(gpu,raster,light,sequence)
        result = damage.evaluate(g,gpu,ref,raster,light,list(sequence.values()))
        require(ref.comparisons==2*len(names),'missing scissor or layered checks')
        ordinary = []
        for name,row in zip(names,result['updates'],strict=True):
            row['transition'] = name
            if name in ref.changed:
                row['filtered_changes'] = ref.changed[name]
            if name in ('near_crossing','return_to_floor'):
                require(row['layered_area']==row['shared_area']==6*SIDE*SIDE,
                        'teleport must update the complete map in both directions')
            else:
                ordinary.append(row)
        result.update(shared_samples_lower_bound=shared,
                      four_read_receivers_per_mode=len(names)*len(ref.points),
                      four_read_mismatches=0,
                      nonteleport_resolved_fraction={
                          k:sum(r[k+'_area'] for r in ordinary)/(len(ordinary)*6*SIDE*SIDE)
                          for k in ('shared','layered')})
        return result
    finally:
        raster.close()


def run(folder):
    poses = load(folder)
    src = damage.cc.shaders()
    results = {}
    with cg.Renderer(SIDE,SIDE) as g:
        for name,position in [('above',[.25,-1.4,5.75]),('seam',[1.9,-2.1,3.8])]:
            origin = np.array(position)
            faces,_,_,slopes,z0 = damage.room.projection(origin,12.,-origin[None,:])
            light = SimpleNamespace(faces=faces,slopes=slopes,z0=z0)
            results[name] = trial(g,src,light,poses)
        require(any(row['faces']>1 for row in results['seam']['updates']
                    if row['transition'].startswith('pose')), 'no ordinary seam crossing')
        return dict(spdx='GPL-3.0-or-later',device=g.info['device'],gl=g.info['gl'],
                    interior=SIDE-2*GUARD,guard=GUARD,samples=8,reads=4,
                    glsl_sha256={k:sha(src[k].encode()) for k in
                                 ('cast','fillRects','storeFixed','combinePose','resolveEight','fourReads')},
                    triangles=[dict(tick=p.tick,body=p.body_faces,attachments=len(p.tri)-p.body_faces) for p in poses],
                    results=results,
                    scope=['Six composite avatar poses with opaque bodies and attachments on a controlled trajectory.',
                           'A fixed bar casts behind the dynamic pair. Removal leaves the other dynamic caster in place.',
                           'Attachment appearance changes by 18% horizontal enlargement with identical body and pose.',
                           'Full RG16F map including guards and both four-read visibility channels compared to fresh combined draws.',
                           'The teleport surrounds the lamp and forces all six full faces on entry and exit.',
                           'GPU queries cover clear, current dynamic draw and fixed mask union. Bounds, uploads, posing, receiver lookups and readbacks excluded.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    report = run(args.folder)
    if args.record:
        TARGET.write_text(json.dumps(report,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    for name,row in report['results'].items():
        print(name,row['verified_texels_per_mode'],row['four_read_receivers_per_mode'],
              row['nonteleport_resolved_fraction'],row['gpu_ms_p50_p95'])
