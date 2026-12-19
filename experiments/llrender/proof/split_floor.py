# SPDX-License-Identifier: GPL-3.0-or-later
"""Test paired comparison filtering and receiver-plane gathers on recovered floor geometry."""
import argparse
from collections import Counter, defaultdict
import json
import math
from pathlib import Path

import triangle_replay as tr
import numpy as np
import point_quality as pq
import point_virtual as pv
from replay import require, sha
from room_gpu import Renderer, U, I, P, FLOAT
from split_filter import Filter, SIDE, TARGET as ARRAY, pages, shaders

TARGET = pq.TARGET.with_name('split-floor.json')
CORE = SIDE-2*pq.GUARD


def raster(folder,ref,g):
    _,height,mesh,mask,rs,lamps = pv.load_scene(g,folder,ref)
    truth = pq.point_rays.blocked(mesh,[l for l,_,_ in lamps],rs)
    fov = 2*math.atan(SIDE/CORE)
    for j,(light,far,valid) in enumerate(lamps):
        blocked = np.zeros_like(mask)
        blocked[mask] = truth[j]
        edge = pq.boundary(valid,blocked)
        z = np.stack([g.depth(pq.Camera(light,*axes,fov,pq.NEAR,far),SIDE,SIDE)
                      for axes in pq.FACES])
        yield (ref['tick'],j,z,rs[valid[mask]]-light,light[2]-height,far,valid,edge,blocked)


def project(delta,height,far):
    # On a plane at constant height, the reciprocal axial distance and
    # therefore projected depth are affine in face coordinates. Bias the
    # entire plane by 1 mm towards the lamp before differentiating.
    require(height>.001,'light inside receiver')
    axes = np.array(pq.FACES)
    face = np.argmax(delta@axes[:,0].T,axis=1)
    t = np.sum(delta*axes[face,0],axis=1)
    require((t>pq.NEAR).all() and (t<far).all(),'outside depth range')
    uv = np.einsum('ijk,ik->ij',axes[face,1:],delta)/t[:,None]*[-1,1]
    xy = (uv*CORE+SIDE-1)*.5
    k = pq.NEAR/(far-pq.NEAR)
    z = k*(far*height/((height-.001)*t)-1)
    slopes = -k*far/(height-.001)*axes[:,1:,2]*[-1,1]*(2/CORE)
    return np.column_stack((xy,z,face)).astype('f4'),slopes[face].astype('f4')


def compare(g,gl,filt,folder,items,private):
    upload = g.ctx['fn']('glTextureSubImage3D',None,U,I,I,I,I,I,I,I,U,U,P)
    counts = defaultdict(Counter)
    scenes = defaultdict(Counter)
    table = pages(6)
    for tick,j,maps,delta,h,far,valid,edge,blocked in items:
        points,slopes = project(delta,h,far)
        def shade(depth):
            upload(gl.tex,0,0,0,0,SIDE,SIDE,6,0x1902,FLOAT,depth.ctypes.data)
            paired = filt.evaluate(gl,table,points)
            plane = filt.evaluate(gl,table,points,slopes=slopes)
            for kind,v in [('paired',paired),('plane',plane)]:
                require(v.min()>=0 and v.max()<=1,
                        f'{tick}-{j} {kind} extrema {v.min()!r} {v.max()!r}, invalid {(v<0).sum()}')
            return dict(linear=paired[:,0],cubic=paired[:,1],planeLinear=plane[:,0],planeCubic=plane[:,1])
        empty = shade(1-pq.plane_depth(h,far,SIDE))
        actual = shade(maps)
        # Reuse the historical 64-ray disk masks only after independently
        # reproducing the geometry, receiver masks and centre-ray answers.
        with np.load(folder/'point-virtual'/f'{tick}-{j}.npz') as prev:
            require(all(np.array_equal(prev[key],a) for key,a in
                        [('valid',valid),('blocked',blocked),('edge',edge)]),'changed reference')
            area = prev['disk']
        values = {}
        for mode,lit in actual.items():
            field = np.zeros_like(area)
            field[valid] = lit
            values[mode] = field
            c = pq.compare(field,valid,edge,blocked)
            c.update(empty_dark=int((empty[mode]<.5).sum()),
                     empty_loss_10=int((empty[mode]<.9).sum()),
                     area_edge_sum=float(abs(field[edge]-area[edge]).sum(dtype=float)),
                     area_sum=float(abs(lit-area[valid]).sum(dtype=float)))
            counts[mode].update(c)
        scenes[tick].update(lamps=1,pairs=len(points),edge=int(edge.sum()),blocked=int(blocked[valid].sum()),
                            sloped=int(np.count_nonzero(points[:,3])))
        if private:
            private.mkdir(exist_ok=True,parents=True)
            np.savez_compressed(private/f'{tick}-{j}.npz',valid=valid,edge=edge,disk=area,**values)
    totals = sum(scenes.values(),Counter())
    for name in ('planeLinear','planeCubic'):
        require(counts[name]['empty_loss_10']==0,'false shadow on the clear receiver')
    for count in counts.values():
        count['area_edge_mae'] = count.pop('area_edge_sum')/totals['edge']
        count['area_mae'] = count.pop('area_sum')/totals['pairs']
    return dict(totals),scenes,pq.describe(counts,totals['pairs'],totals['edge'])


def run(folder,private):
    original = json.loads(pq.TARGET.read_bytes())
    require(tuple(s['tick'] for s in original['samples'])==pq.TICKS and CORE==512,'floor corpus')
    src = shaders()
    items = []
    with pq.Study(pq.W,pq.W) as gpu:
        for record in original['samples']:
            items.extend(raster(folder,record,gpu))
            print(record['tick'],len(items),'cumulative point lights',flush=True)
    with Renderer(SIDE,SIDE) as gpu:
        gl = tr.Replay(gpu,src,np.zeros((6,4,4),'f4'),side=SIDE)
        filt = Filter(gpu,src)
        totals,scenes,rows = compare(gpu,gl,filt,folder,items,private)
        require(totals['pairs']==original['pairs'] and totals['edge']==original['edge_band']
                and totals['blocked']==original['blocked'],'incomplete receiver coverage')
        return dict(spdx='GPL-3.0-or-later',device=gpu.info['device'],gl=gpu.info['gl'],
                    glsl_sha256={k:sha(src[k].encode()) for k in ('shade','shadePlane')},
                    interior=CORE,guard=pq.GUARD,totals=totals,scenes=scenes,results=rows,
                    scope=['Three recorded room samples, recovered opaque static geometry only, both windings.',
                           'Fresh guarded reversed D32F faces and centre rays. Disk reference from point_virtual.py.',
                           '1 mm vertical offset on all receivers. Empty control is an unobstructed infinite floor.',
                           'One fixed comparison depth per receiver versus an affine comparison at every tap.',
                           'Visibility before light power, material response or tone mapping. No frame timing.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--private',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    result = run(args.folder,args.private)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(result['totals'],result['results'])
