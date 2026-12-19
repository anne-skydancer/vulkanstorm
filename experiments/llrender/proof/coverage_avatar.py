# SPDX-License-Identifier: GPL-3.0-or-later
"""Ground silhouettes of six real poses. Separate a body proxy from receiver filtering."""
import argparse
from collections import Counter
import json
from pathlib import Path
from types import SimpleNamespace

import coverage_compare as cc
import coverage_motion as motion
import coverage_person as body
import numpy as np
from replay import require

cg = cc.cg
TARGET = cc.TARGET.with_name('coverage-avatar.json')


def offset_lamp(scene,side=False):
    # A repeatable extra view of each pose, above and to one side. It is
    # never included in the observed lamp counts or used to select the proxy.
    h = 5.75
    o = np.array([0.,-4.45,h] if side else [-2.2,-1.45,h])
    xy = scene.floorXY.reshape(-1,2)
    if side:
        xy = xy+[0.,.95]
    full = np.column_stack((xy,np.zeros(len(xy))))
    faces,_,points,slopes,z0 = cc.room.projection(o,12.,full-o)
    faces[:,0,2] += scene.height
    lamp = SimpleNamespace(faces=faces,slopes=slopes,z0=z0,points=points,valid=scene.mask)
    lamp.jobs = jobs_for(scene.indices,lamp)
    return lamp


def jobs_for(tri,lamp):
    layers = np.unique(lamp.points[:,3]).astype('u4')
    return np.array([[tri.size,1,0,0,i] for i in layers],'u4')


def compare(truth,trial,where,near):
    a,b = truth&where,trial&where
    return Counter(samples=int(where.sum()),blocked=int(a.sum()),predicted=int(b.sum()),
                   union=int((a|b).sum()),intersection=int((a&b).sum()),
                   near_feet=int((a&near).sum()),kept_near_feet=int((a&b&near).sum()))


def summary(counts):
    return dict(**counts,iou_pct=round(100*counts['intersection']/max(1,counts['union']),3),
                blocked_area_ratio=round(counts['predicted']/max(1,counts['blocked']),4),
                near_foot_retention_pct=round(100*counts['kept_near_feet']/max(1,counts['near_feet']),3))


def render(gpu,scene,light,v,tri,time=False):
    r = cg.cr.Raster(gpu.g,gpu.src,light.faces,8)
    try:
        # Keep the original spatial culler on the original mesh. The
        # person is small enough to submit whole to each requested face.
        full = light.jobs
        small = jobs_for(tri,light)
        work = cg.upload(gpu.g,scene.v,scene.indices,full)
        control,t0 = cc.render(gpu,r,work,light,scene.tick,(4,),time)
        work = cg.upload(gpu.g,v,tri,small)
        person,t1 = cc.render(gpu,r,work,light,scene.tick+100,(4,),time)
        submitted = [int(np.dot(x[:,0].astype('u8'),x[:,1].astype('u8'))//3) for x in (full,small)]
        return control['s8_r4_gentle'],person['s8_r4_gentle'],submitted,(t0,t1)
    finally:
        r.close()


def pose(folder,scene,gpu,totals,private):
    v,tri,feet = body.person(folder,scene.tick,scene.key,scene.centre)
    require(v.ndim==2 and tri.shape[1]==3 and tri.max()<len(v) and feet.shape==(2,3),'caster arrays')
    delta = (scene.floorXY[:,:,None,:]-feet[:,:2])
    near = np.min((delta**2).sum(3),axis=2)<.10**2
    counts = {k:Counter() for k in totals}
    submitted = np.zeros(2,dtype='i8')
    peak = np.argmax([np.count_nonzero(l.blocked&l.valid&l.in_range) for l in scene.lights])
    active = 0
    for j,lamp in enumerate(scene.lights):
        full,person,n,times = render(gpu,scene,lamp,v,tri,j==peak)
        if j==peak:
            timing = dict(samples=len(lamp.points),triangles=n,full=times[0],person=times[1])
        submitted += n
        where = lamp.valid&lamp.in_range
        active += int(where.any())
        for name,mask in [('axial',lamp.valid),('sphere',where)]:
            counts[name+'_full'].update(compare(lamp.blocked,full<.5,mask,near))
            counts[name+'_person'].update(compare(lamp.blocked,person<.5,mask,near))
        counts['sphere_same_filter'].update(compare(full<.5,person<.5,where,near))
    for k,c in counts.items():
        totals[k].update(c)
    if private:
        private.mkdir(exist_ok=True,parents=True)
        for side in (False,True):
            full,person,_,_ = render(gpu,scene,offset_lamp(scene,side),v,tri)
            for field in (full,person):
                require(min(field[[0,-1]].min(),field[:,[0,-1]].min())>.99,'clipped test shadow')
            name = 'side' if side else 'pose'
            np.savez_compressed(private/f'{name}-{scene.tick}.npz',full=full,person=person)
    print(scene.tick,len(tri),submitted.tolist(),summary(counts['sphere_person']),flush=True)
    return dict(tick=scene.tick,lights=len(scene.lights),in_sphere=active,
                triangles=[len(scene.indices),len(tri)],submitted=submitted.tolist(),
                feet_above_grid_m=(feet[:,2]-scene.height).round(5).tolist(),
                gpu_ms_p50_p95=timing,counts={k:summary(c) for k,c in counts.items()})


def run(folder,private):
    src = cg.shaders()
    totals = {k:Counter() for k in ('axial_full','axial_person','sphere_full','sphere_person','sphere_same_filter')}
    with cg.Renderer(cg.SIDE,cg.SIDE) as g:
        gpu = cg.Coverage(g,src)
        poses = [pose(folder,s,gpu,totals,private) for s in motion.scenes(folder)]
    require(len(poses)==6 and totals['axial_full']['samples']==4683716 and
            totals['sphere_full']['samples']==2958651 and totals['sphere_full']['blocked']==111316,
            'different full receiver census')
    n = np.sum([row['submitted'] for row in poses],axis=0)
    return dict(spdx='GPL-3.0-or-later',device=g.info['device'],gl=g.info['gl'],
                interior=512,guard=16,raster_samples=8,reads=4,submitted=n.tolist(),
                lamps=sum(row['lights'] for row in poses),in_sphere=sum(row['in_sphere'] for row in poses),
                summary={k:summary(c) for k,c in totals.items()},poses=poses,
                scope=['All six captured poses. Original nonzero-base-alpha geometry with both windings opaque.',
                       'Ground only, one 4 m square 1 mm below lowest vertex. No self-shadow substitution.',
                       'Full geometry uses current-position range rejection. The whole proxy draws on each receiver face.',
                       'Each sample compares to independent full centre rays unless labelled same_filter.',
                       'Foot neighbourhood is the union of 10 cm circles around the two projected sole positions in XY.',
                       'Per-pose timings use the light with the most blocked in-range ground receivers. No frame-rate estimate.',
                       'The diagnostic images use a separate fixed lamp offset, excluded from all metrics.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--private',type=Path)
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    report=run(args.folder,args.private)
    if args.record:
        TARGET.write_text(json.dumps(report,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(report['submitted'],report['summary']['sphere_person'])
