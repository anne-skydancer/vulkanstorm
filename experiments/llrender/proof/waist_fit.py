# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay the private six-pose wearer series against complete creator silhouettes.

python -B experiments/llrender/proof/waist_fit.py <folder with packets and closed.log> [--record]
The output contains aggregate geometry and visibility statistics only.
"""
import argparse
from collections import Counter
from contextlib import redirect_stdout
import hashlib
import io
import json
import os
from pathlib import Path
import re
import tempfile
from unittest.mock import patch

import schedule_triangles as st  # establish single-thread BLAS before importing NumPy
import numpy as np

import proxy_gpu_test as gpu
import proxy_reduce
from replay import require

TICKS = range(7,13)  # first complete outfit through the end of the session
CAP = 49152
TARGETS = (CAP//4,8000,86103//16)
WAIST, HALF_WIDTH, RANGE, VIEWS = 1.16,.10,2.,8
OUTPUT = Path(__file__).resolve().parents[1]/'evidence/waist-fit.json'


def recipes(part, body, cache):
    """Freeze the previous 1/16 policy independently of the viewer fix."""
    p = part.vertices['position']
    raw = part.indices.reshape(-1,3)
    n = len(raw)
    if n<=8 or n>131072 or len(p)>65536:
        return None
    key = (part.face,len(p),raw.tobytes(),None if body else p.tobytes())
    if key in cache:
        return cache[key]

    def reduce(goal, mode):
        return proxy_reduce.simplify(p,raw,[n],goal,mode)[0]

    goal = max(8,n//(3 if body else 16))
    ids = reduce(goal,'safe')
    if not body and 2*len(ids)>=n:
        ids = reduce(goal,'sloppy')
    if len(ids)<=1 or len(ids)>=n or (not body and (2*len(ids)>=n or len(np.unique(ids))==len(p))):
        cache[key] = None
    else:
        options = {'prior':ids}
        if not body and len(ids)>CAP//4:
            for target in TARGETS:
                retry = reduce(target,'sloppy')
                require(1<len(retry)<=target and 2*len(retry)<n and len(np.unique(retry))<len(p),
                        'invalid spatial retry')
                options[str(target)] = retry
        cache[key] = options
    return cache[key]


def pose(folder, tick, cache, digest):
    path = folder/'packets'/f'{tick}.m1'
    raw, payload = path.read_bytes(),path.with_suffix('.m1g').read_bytes()
    digest.update(hashlib.sha256(raw).digest())
    digest.update(hashlib.sha256(payload).digest())
    scene = st.decode(raw)
    frame = st.unpack(raw,payload)
    avatars,_,_ = st.sd.census(folder,tick,frame.camera.eye)
    require(len(avatars)==1,'expected exactly one non-control wearer')
    owner, = avatars
    xyz, original, fitted = [],[],[]
    counts = Counter()
    offset = 0
    for slot,mesh in frame.meshes.items():
        item = scene.items[slot]
        if item.flags&st.HUD or (item.key!=owner and item.parent!=owner):
            continue
        body = item.key==owner
        for part in mesh.parts:
            counts['parts'] += 1
            if part.material.base[3]<=0:
                counts['hidden'] += 1
                continue
            positions = st.skin(part)
            creator = part.indices.reshape(-1,3)
            xyz.append(positions)
            original.append(creator+np.uint32(offset))
            choices = recipes(part,body,cache)
            if choices is not None:
                counts['body_parts' if body else 'worn_parts'] += 1
                if len(choices)>1:
                    counts['oversize_parts'] += 1
                    counts['oversize_input'] += len(creator)
                    counts['oversize_safe'] += len(choices['prior'])
                    counts['worn_before_oversize'] = counts['worn_uncapped']
                counts['body' if body else 'worn_uncapped'] += len(choices['prior'])
                fitted.append((body,offset,choices))
            else:
                counts['unfitted'] += 1
            offset += len(positions)

    v = np.concatenate(xyz)
    indices = {'creator':np.vstack(original)}
    counts['creator'] = len(indices['creator'])
    require(counts == dict(parts=62,hidden=4,unfitted=3,body_parts=1,worn_parts=54,
                           oversize_parts=1,oversize_input=86103,oversize_safe=27992,
                           body=340,worn_before_oversize=33130,worn_uncapped=64508,creator=465322),
            'different or incomplete wearer series')
    require(np.isfinite(v).all() and int(indices['creator'].max())<len(v),'bad posed geometry')
    # One common vertical origin and framing, including any parts omitted
    # by a reduction. Never refit a camera to the candidate.
    used = v[np.unique(indices['creator'])]
    lo,hi = used.min(0),used.max(0)
    v -= [*(.5*(lo+hi))[:2],lo[2]]
    for mode in ('prior',*map(str,TARGETS)):
        emitted,streams = 0,[]
        for body,first,choices in fitted:
            ids = choices.get(mode,choices['prior'])
            if not body:
                if emitted+len(ids)>CAP:
                    require(mode=='prior' and len(choices)>1,'unrelated face exceeded cap')
                    continue
                emitted += len(ids)
            streams.append(ids+np.uint32(first))
        indices[mode] = np.vstack(streams)
        require(emitted=={'prior':36516,'12288':48541,'8000':44244,'5381':41615}[mode] and
                len(indices[mode])==counts['body']+emitted, 'unexpected retained triangles')
    return owner,dict(counts),v,indices


def gap_mm(z,triangles):
    # A triangle occupies a continuous height interval. The union detects
    # any entirely empty horizontal band, independent of lighting or filter.
    ends = z[triangles]
    low,high = ends.min(1),ends.max(1)
    bottom,top = WAIST-HALF_WIDTH,WAIST+HALF_WIDTH
    include = (low<=top)&(high>=bottom)
    low,high = low[include],high[include]
    order = np.argsort(low)
    before = np.maximum.accumulate(np.r_[bottom,high[order]])
    return round(max(0.,float(np.max(np.r_[low[order],top]-before)))*1000,4)


def measure(device, v, indices, totals):
    n = gpu.INTERIOR
    grid = np.arange(n,dtype='f4')+(gpu.SIDE-n)//2
    x,y = np.meshgrid(grid,grid)
    probes = np.column_stack((x.ravel(),y.ravel(),np.zeros(x.size),np.full(x.size,6.))).astype('f4')
    slab = np.abs((grid-(gpu.SIDE-1)*.5)*RANGE/(n*.5))<=HALF_WIDTH
    for angle in range(VIEWS):
        phase = angle*2*np.pi/VIEWS
        c,s = np.cos(phase),np.sin(phase)
        xyz = np.column_stack([v[:,0]*c-v[:,1]*s,v[:,2]-WAIST,RANGE+v[:,0]*s+v[:,1]*c])
        require(np.max(np.abs(xyz[:,:2])/xyz[:,2,None])<.95 and
                xyz[:,2].min()>gpu.N and xyz[:,2].max()<6.,'clipped caster')
        for name,ids in indices.items():
            device.raster(xyz,ids)
            shadow = 1-device.query(probes).reshape(n,n)
            require(np.isfinite(shadow).all() and shadow.min()>=-1.e-6 and
                    shadow.max()<=1.000001,'invalid visibility')
            if name=='creator':
                reference = shadow
                continue
            for band,a,b in [('full',reference,shadow),('waist',reference[slab],shadow[slab])]:
                row = totals[name][band]
                original,replay = a>=.5,b>=.5
                kept = int((original & replay).sum())
                missing = int((original & ~replay).sum())
                extra = int((~original & replay).sum())
                require(kept+missing>0,'empty reference')
                row.update(kept=kept,missing=missing,extra=extra,
                           absolute_error=float(np.abs(a-b).sum(dtype='f8')),pixels=a.size)
                row['worst_loss'] = max(row['worst_loss'],missing/(kept+missing))


def summary(row):
    kept,miss,extra = (row[k] for k in ('kept','missing','extra'))
    return dict(reference=kept+miss,missing=miss,extra=extra,
                retained=kept/(kept+miss),iou=kept/(kept+miss+extra),
                worst_view_retained=1-row['worst_loss'],pixels=row['pixels'],
                mean_absolute_visibility_error=row['absolute_error']/row['pixels'])


def run(folder):
    with (folder/'closed.log').open(encoding='utf-8',errors='replace') as log:
        captures = [tuple(map(int,m.groups())) for line in log if
                    (m := re.search(r'M5 wearer capture saved=1 triangles=(\d+) body=(\d+)\b',line))]
    require(len(captures)==1,'expected one saved wearer capture')
    total,classic = captures[0]
    modes = ('prior',*map(str,TARGETS))
    totals = {m:dict(full=Counter(),waist=Counter()) for m in modes}
    gaps = {m:[] for m in ('creator',*modes)}
    digest = hashlib.sha256()
    cache = {}
    owner = None
    gpu.TMP.mkdir(parents=True,exist_ok=True)
    with patch.dict(os.environ,TEMP=str(gpu.TMP),TMP=str(gpu.TMP)), tempfile.TemporaryDirectory(dir=gpu.TMP) as tmp:
        sources = gpu.stages(Path(tmp))
        with redirect_stdout(io.StringIO()):
            device = gpu.Device(sources)
        try:
            for tick in TICKS:
                key,counts,xyz,indices = pose(folder,tick,cache,digest)
                require(owner is None or owner==key,'wearer changed')
                owner = key
                for mode,ids in indices.items():
                    gaps[mode].append(gap_mm(xyz[:,2],ids))
                measure(device,xyz,indices,totals)
            gl = device.ctx['get_string'](0x1F02).decode()
            gpu_name = device.ctx['get_string'](0x1F01).decode()
        finally:
            device.close()
    require(not any(gaps['creator']) and min(gaps['prior'])>0,'waist omission not reproduced')
    results = {}
    for mode in modes:
        worn = len(indices[mode])-counts['body']
        require(mode=='prior' or not any(gaps[mode]),'empty band after retry')
        results[mode] = dict(worn=worn,waist_triangles=worn-36516,headroom=CAP-worn,
                             total=len(indices[mode]),max_empty_band_mm=gaps[mode],
                             full=summary(totals[mode]['full']),waist=summary(totals[mode]['waist']))
    require(total==results['prior']['total'] and classic==counts['body'],'live caster count mismatch')
    return dict(spdx='GPL-3.0-or-later',gl=gl,gpu=gpu_name,ticks=list(TICKS),
                saved_live_caster=dict(total=total,classic=classic,worn=total-classic),
                packet_digest_chain=digest.hexdigest(),cap=CAP,per_pose=counts,
                creator_max_empty_band_mm=gaps['creator'],views_per_pose=VIEWS,
                map_width=gpu.INTERIOR,samples=8,reads=4,results=results,
                scope=[
                    'One recorded non-control wearer, six complete poses. Warm reductions of non-HUD parts with positive base alpha. All such surfaces are opaque and two-sided.',
                    'Prior totals match the saved live caster in the same session. Packet order simulates admission. Bind-space reduction uses first-reference vertex numbering. Matching counts do not establish triangle identity.',
                    'Only the oversized safe reduction changes. Numeric labels give spatial triangle targets. The cap excludes the classic body.',
                    'Empty bands are the widest unoccupied triangle height intervals in the slab 1.16 m plus or minus 0.10 m above the lowest visible source vertex.',
                    'Eight synthetic horizontal point-light views per pose at 2 m. Compare against all visible source triangles at 50 percent shadow. Waist rows use the slab height at the central plane.',
                    'No receiver material, room occluders, motion between packets, appearance acceptance or viewer timing.'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    text = json.dumps(run(args.folder),indent=2,allow_nan=False)+'\n'
    if args.record:
        OUTPUT.write_bytes(text.encode('ascii'))
    print(text,end='')
