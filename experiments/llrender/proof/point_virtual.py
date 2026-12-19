# SPDX-License-Identifier: GPL-3.0-or-later
"""Native sparse point pages, compared to full grids and independent rays."""
import argparse
from collections import Counter
import json
from pathlib import Path
import time

import numpy as np

import point_area
import point_rays
from point_quality import (TARGET as ORIGINAL, EMITTER, H, W, TICKS, boundary, census,
                           geometry, unpack)
from point_residency import Pool, PAGE_COUNT, Transitions
from point_virtual_controls import checks
from point_virtual_gpu import Virtual, SIDE, PAGE, PITCH
from replay import require, sha
from room_replay import viewpoint

TARGET = ORIGINAL.with_name('point-virtual.json')
SAMPLES = 64


def load_scene(gpu,folder,ref):
    tick = ref['tick']
    path = folder/'packets'/f'{tick}.m1'
    raw,payload = path.read_bytes(),path.with_suffix('.m1g').read_bytes()
    require(sha(raw)==ref['census_sha256'] and sha(payload)==ref['geometry_sha256'],'wrong recording')
    frame = unpack(raw,payload)
    parts,triangles,height,_ = geometry(frame)
    gpu.prepare(parts,share=True)
    mask,receivers = gpu.floor(frame.camera,height)
    _,lights,digest = census(folder,tick,frame.camera.eye)
    require(digest==ref['census_sha256'],'census changed')
    lamps = []
    for _,spot,pose,params in lights:
        if spot or pose[2]<=height:
            continue
        light,far = np.array(pose[:3]),1.5*params[6]
        valid = np.zeros_like(mask)
        valid[mask] = np.linalg.norm(receivers-light,axis=1)<far
        if valid.any():
            lamps.append((light,far,valid))
    require(len(lamps)==ref['in_range'] and len(receivers)==ref['floor_pixels'],'receiver drift')
    return frame.camera,height,triangles,mask,receivers,lamps


def place(gpu,pool,scores,rev,completed,light,far,fail=False,offset=0):
    start = time.perf_counter_ns()
    pool.update(scores,rev,completed)
    draw = {k:s+offset for k,s in pool.draw.items()}
    gpu.timings['plan_cpu_ms'].append((time.perf_counter_ns()-start)/1e6)
    if draw:
        gpu.raster(light,far,'sparse',draw)
    cells = {k:s+offset for k,s in pool.finish(not fail).items()}
    require(not fail or not draw.keys()&cells.keys(),'failed page published')
    return cells,len(draw)


def compare(values,valid,edge,blocked,area):
    hard,soft = values[...,0],values[...,1]
    require(np.min(values[valid])>=0,'uncovered receiver')
    out = Counter()
    for name,pixels in (('hard',hard),('soft',soft)):
        wrong = (pixels<.5)!=blocked
        delta = abs(pixels-area)
        out[name+'_wrong'] = int((valid&wrong).sum())
        out[name+'_edge_wrong'] = int((edge&wrong).sum())
        out[name+'_absolute'] = float(delta[valid].sum(dtype=float))
        out[name+'_edge_absolute'] = float(delta[edge].sum(dtype=float))
        out[name+'_large'] = int((valid&(delta>.25)).sum())
    out['capped'] = int((values[valid,3]>0).sum())
    return out


def describe(counts,total,band):
    require(total>band>0,'empty comparison')
    rows = []
    for mode,c in counts.items():
        row = dict(grid=mode,capped=c['capped'])
        for name in ('hard','soft'):
            row[name] = dict(centre_errors=c[name+'_wrong'],
                edge_centre_errors=c[name+'_edge_wrong'],
                edge_error_percent=round(100*c[name+'_edge_wrong']/band,5),
                disk_mae=round(c[name+'_absolute']/total,8),
                edge_disk_mae=round(c[name+'_edge_absolute']/band,8),
                disk_error_over_quarter=c[name+'_large'])
        rows.append(row)
    return rows


def motion(gpu,cam,height,light,far,revision,*,feedback=None,move_lamp=False):
    # Reconstruct the camera mask at each step. For temporal comparison also
    # query every receiver from the original view at fixed world coordinates.
    # Retain exactly those same positions, even if a test view hides some.
    mask,rs = gpu.floor(cam,height)
    if move_lamp:
        require(feedback is not None,'motion needs the spare bank')
        shifted = light+np.array([.18,-.07,0.])
        gpu.configure(shifted-cam.eye,far)
        gpu.raster(shifted,far,'roots')
        shifted_root = gpu.shade({})
        gpu.raster(shifted,far,'dense')
        shifted_ref = gpu.shade()
    gpu.configure(light-cam.eye,far)
    gpu.raster(light,far,'roots')
    root = gpu.shade({})
    gpu.raster(light,far,'dense')
    ref = gpu.shade()
    valid = ref[...,0]>=0
    changed = 0
    if move_lamp:
        valid &= shifted_ref[...,0]>=0
        changed = int((abs(ref[valid,1]-shifted_ref[valid,1])>.25).sum())
        require(changed>0,'ineffective displacement')
    packed = np.zeros((H,W,4),np.float32)
    packed[mask,:3],packed[mask,3] = rs-cam.eye,1
    base = gpu.demand()
    capacity = max(2,len(base)//2)
    pool = Pool(capacity,max(1,capacity//3))
    budget = pool.budget
    offset = 0
    scores = {}
    rows = []
    last = None
    fades = Transitions(capacity)
    # Force pressure and writes in flight. Drop a complete submitted batch,
    # invalidate at the turn and hold both ends to check convergence.
    path = [0]*8+[.25,.5,.75,1,1,.75,.5,.25]+[0]*12
    for i,t in enumerate(path):
        if i==12 and move_lamp:
            light,root,ref = shifted,shifted_root,shifted_ref
        eye = viewpoint(cam,(.2*t,.55*t,0),yaw=28*t,pitch=-6*t)
        gpu.floor(eye,height)
        gpu.configure(light-eye.eye,far)
        observed = gpu.demand()
        if feedback is None:
            scores = observed
        else:
            # One display late. Feedback controls priority only. Pose and
            # content IDs are checked independently at publication.
            if i:
                packet = feedback.poll()
                require(packet is not None and packet[0]==(revision,i-1),'feedback lag')
                votes = packet[1][0]
                scores = {int(k):int(votes[k]) for k in np.flatnonzero(votes)}
                require(scores==previous,'wrong delayed demand')
            previous = observed
            if i+1<len(path):
                require(feedback.issue((revision,i),[[*(light-eye.eye),far]]),'feedback full')
        if i==12:
            if feedback is not None:
                # Keep only priority and transition weights. Draw ALL
                # continuing pages plus the six roots into disjoint storage.
                # Old slots remain untouched until their last reader retires.
                offset = 6+capacity
                pool = Pool(capacity,capacity)
            gpu.raster(light,far,'roots',root_slot=offset)
        rev = (revision,i>=12)
        requests = fades.request(scores,revision if feedback is not None else rev)
        cells,count = place(gpu,pool,requests,rev,max(0,pool.submission-2),light,far,
                            fail=i==1,offset=offset)
        if offset and i==12:
            require(count==len(cells)==len(requests),'incomplete replacement')
            pool.budget = budget
        weights = fades.publish(cells)
        current = gpu.shade(cells,weights)
        require(int((current[...,0]>=0).sum())<=sum(observed.values()),'moving vote count')
        gpu.upload(gpu.positions,0,0,0,W,H,0x1908,0x1406,packed.ctypes.data)
        gpu.configure(light-cam.eye,far)
        fixed = gpu.shade(cells,weights)
        w = fixed[valid,2,None]
        actual = fixed[valid,:2]
        expected = ref[valid,:2]*w+root[valid,:2]*(1-w)
        error = abs(expected-actual)
        require(error.max()<1.e-5,'mixed grid, stale page or guard leak '+str(error.max()))
        steps = np.zeros(len(w)) if last is None else abs(actual[:,1]-last)
        last = actual[:,1]
        rows.append(dict(requests=len(scores),drawn=count,published=len(cells),
                         fine=int((w==1).sum()),fading=int(((w>0)&(w<1)).sum()),
                         root=int((w==0).sum()),max_delta=round(float(steps.max()),6),
                         over_quarter=int((steps>.25001).sum())))
    require(all(r['drawn']==0 and r['max_delta']==0 for r in rows[-3:]),'held view did not settle')
    require(rows[1]['drawn'] and any(r['fine'] for r in rows) and any(r['root'] for r in rows),
            'pressure controls inactive')
    ordinary = [r for i,r in enumerate(rows) if i!=12 or (feedback is not None and not move_lamp)]
    require(not any(r['over_quarter'] for r in ordinary),'same-revision pop')
    return dict(capacity=capacity,draw_budget=pool.budget,displays=len(path),
                **(dict(shifted_over_quarter=changed) if feedback is not None else {}),
                fixed_receivers=int(valid.sum()),failed_batch_pages=rows[1]['drawn'],
                maximum_delta=max(r['max_delta'] for r in ordinary),
                steps_over_quarter=sum(r['over_quarter'] for r in ordinary),
                revision_delta=rows[12]['max_delta'],revision_over_quarter=rows[12]['over_quarter'],
                held_last_three_delta=0,frames=rows)

def study(folder,private=None):
    original = json.loads(ORIGINAL.read_bytes())
    require(tuple(r['tick'] for r in original['samples'])==TICKS,'incomplete corpus')
    counts = {k:Counter() for k in ('root','sparse')}
    rows = []
    total = band = missed = mismatches = 0
    worst = 0.
    with Virtual(W,W) as gpu:
        controls = checks(gpu)
        for ref in original['samples']:
            tick = ref['tick']
            cam,height,triangles,mask,rs,lamps = load_scene(gpu,folder,ref)
            print('rays',tick,len(rs),len(lamps),flush=True)
            lights = [l for l,_,_ in lamps]
            truth = point_rays.blocked(triangles,lights,rs)
            disk = point_area.visibility(triangles,lights,rs,EMITTER,SAMPLES)
            pages = []
            edges = []
            for j,(light,far,valid) in enumerate(lamps):
                blocked = np.zeros_like(mask)
                blocked[mask] = truth[j]
                area = np.zeros_like(mask,dtype=np.float32)
                area[mask] = disk[j]
                edge = boundary(valid,blocked)
                edges.append(int(edge.sum()))
                total += int(valid.sum())
                band += edges[-1]
                gpu.configure(light-cam.eye,far)
                votes = gpu.demand()
                pages.append(len(votes))
                gpu.raster(light,far,'roots')
                root = gpu.shade({})
                gpu.raster(light,far,'dense')
                dense = gpu.shade()
                require(int((dense[...,0]>=0).sum())<=sum(votes.values()),'vote count')
                missed += int(((dense[...,0]>=0)!=valid).sum())
                cells,_ = place(gpu,Pool(PAGE_COUNT,PAGE_COUNT),votes,(tick,j),0,light,far)
                sampled = gpu.shade(cells)
                require((sampled[valid,2]==1).all(),'uncovered fine pages')
                diff = abs(dense[valid]-sampled[valid])
                worst = max(worst,float(diff.max()))
                mismatches += int((diff.max(1)>1.e-5).sum())
                for mode,out in [('root',root),('sparse',sampled)]:
                    counts[mode].update(compare(out,valid,edge,blocked,area))
                if private:
                    private.mkdir(exist_ok=True,parents=True)
                    np.savez_compressed(private/f'{tick}-{j}.npz',valid=valid,edge=edge,blocked=blocked,
                                        disk=area,root=root[...,:2],sparse=sampled[...,:2])
            print('pages',tick,pages,'raster difference',mismatches,worst,flush=True)
            j = int(np.argmax(edges))
            move = motion(gpu,cam,height,*lamps[j][:2],(tick,j))
            rows.append(dict(tick=tick,geometry_sha256=ref['geometry_sha256'],
                             census_sha256=ref['census_sha256'],lamps=len(lamps),
                             requested=pages,pressure_lamp_index=j,pressure=move))
            print('motion',tick,move['maximum_delta'],move['steps_over_quarter'],flush=True)
        timings = {name:[round(float(v),6) for v in np.percentile(data,[50,95])]
                   for name,data in gpu.timings.items()}
    require(total==original['pairs'] and band==original['edge_band'],'reference drift')
    require(missed==0 and mismatches==0,'coverage or native depth mismatch')
    results = describe(counts,total,band)
    require(results[1]['hard']['edge_centre_errors']<results[0]['hard']['edge_centre_errors'],
            'no edge improvement')
    return dict(spdx='GPL-3.0-or-later',**gpu.info,pairs=total,edge_band=band,
                lamps=sum(r['lamps'] for r in rows),fine_pages=sum(sum(r['requested']) for r in rows),
                fine_width=SIDE,root_width=PAGE,physical_pitch=PITCH,
                missed=missed,sparse_dense_max=worst,disk_samples=SAMPLES,radius_m=EMITTER,
                controls=controls,results=results,samples=rows),timings


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--private',type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--record',action='store_true')
    mode.add_argument('--verify',action='store_true')
    args = parser.parse_args()
    result,timings = study(args.folder,args.private)
    print(result['results'],timings,flush=True)
    if args.record:
        result['diagnostic_ms_median_p95'] = timings
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    if args.verify:
        expected = json.loads(TARGET.read_bytes())
        del expected['diagnostic_ms_median_p95']
        require(result==expected,'virtual point replay drift')
