# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay the warmed fitted wearer against all visible full-detail front and rear receivers.

python -B proxy_fitted_self.py <M1 room folder> --record
"""
import argparse
import json
import os
from pathlib import Path
import re
import tempfile
from unittest.mock import patch

import proxy_self as baseline
import proxy_reduce
import numpy as np
from replay import require,sha

crowd,gpu=baseline.crowd,baseline.gpu
TARGET=baseline.TARGET.with_name('proxy-fitted-self.json')
FITTED=crowd.HEADER.with_name('llproxyfit.h')
CLASSIC=crowd.HEADER.with_name('llproxyclassic.h')
CAP=49152
DIVISOR=16


def selection(part,classic,cache):
    p=part.vertices['position']
    raw=part.indices.reshape(-1,3)
    n=len(raw)
    if n<=8 or n>131072 or len(p)>65536:
        return None,'size',False
    # A classic mesh morphs between frames. Select once on the earliest
    # occurrence of each topology. The vertices will be posed afresh.
    key=(part.face,len(p),raw.tobytes(),None if classic else p.tobytes())
    if key in cache:
        ids,mode=cache[key]
        return ids,mode,True
    goal=max(8,n//(3 if classic else DIVISOR))
    mode='safe'
    ids,_=proxy_reduce.simplify(p,raw,[n],goal,mode)
    if not classic and 2*len(ids)>=n:
        mode='sloppy'
        ids,_=proxy_reduce.simplify(p,raw,[n],goal,mode)
    elif not classic and len(ids)>CAP//4:
        retry,_=proxy_reduce.simplify(p,raw,[n],CAP//4,'sloppy')
        if 1<len(retry)<=CAP//4 and len(np.unique(retry))<len(p):
            ids,mode=retry,'sloppy'
    if len(ids)<=1 or len(ids)>=n or (not classic and (2*len(ids)>=n or len(np.unique(ids))==len(p))):
        ids=None
        mode='irreducible'
    cache[key]=ids,mode
    return ids,mode,False


def prepare(folder):
    prior=json.loads(crowd.rpt.TARGET.read_bytes())['poses']
    cache={}
    poses,records=[],[]
    for (tick,key,box,_),expected in zip(crowd.tr.st.assignments(folder),prior,strict=True):
        parts=[]
        xyz,t,nz,coverage,digest=crowd.tr.st.geometry(folder,tick,key,box,
            on_part=lambda p,i,k: parts.append((p,i,k=='body')))
        require(coverage['complete_linked_geometry'] and tick==expected['tick'] and
                digest==expected['geometry_sha256'],'changed captured geometry')
        xyz=(xyz-.5*(np.asarray(box[:3])+box[3:])).astype('f4')
        classic,attachments=[],[]
        record=dict(tick=tick,classic_parts=0,classic_hits=0,classic_triangles=0,
                    attachment_parts=0,attachment_hits=0,attachment_triangles=0,
                    safe=0,sloppy=0,size=0,irreducible=0,budget=0)
        # Use original CPU stream offsets for deterministic ordering even
        # when several objects share geometry. Never sort by projected size.
        for part,offset,body in sorted(parts,key=lambda row:row[1]):
            if part.material.base[3]==0:
                continue
            ids,mode,hit=selection(part,body,cache)
            if body:
                require(ids is not None,'classic part did not reduce, cannot model a full fitted body')
                classic.append(ids+np.uint32(offset))
                record['classic_parts']+=1
                record['classic_hits']+=int(hit)
                record['classic_triangles']+=len(ids)
                continue
            record['attachment_parts']+=1
            record['attachment_hits']+=int(hit)
            if ids is None:
                record[mode]+=1
                continue
            if record['attachment_triangles']+len(ids)>CAP:
                record['budget']+=1
                continue
            record[mode]+=1
            record['attachment_triangles']+=len(ids)
            attachments.append(ids+np.uint32(offset))
        require(classic and attachments and record['attachment_triangles']<=CAP,'invalid fitted caster')
        require(sum(record[k] for k in ('safe','sloppy','size','irreducible','budget'))==
                record['attachment_parts'],'attachment accounting')
        # The baseline harness calls these slots proxy and body. Use the
        # second slot to measure the contribution of the classic geometry.
        pose=dict(full=crowd.compact(xyz,t[nz].astype('u4')),
                  proxy=crowd.compact(xyz,np.vstack(classic+attachments)),
                  body=crowd.compact(xyz,np.vstack(attachments)))
        record['total_vertices']=len(pose['proxy'][0])
        record['total_triangles']=len(pose['proxy'][1])
        require(record['classic_triangles']+record['attachment_triangles']==record['total_triangles'],
                'lost triangles')
        poses.append(pose)
        records.append(record)
        print(record,flush=True)
    require(len(poses)==6,'incomplete pose series')
    return poses,records


def compare(measured,previous):
    require(measured['visible']==previous['visible'],'receiver silhouette changed')
    for key in ('all_in_range','facing'):
        row,old=measured[key],previous[key]
        require(row['receiver_light_pairs']==old['receiver_light_pairs'] and
                abs(row['reference_mean_visibility']-old['reference_mean_visibility'])<1.e-5,
                'creator reference changed')
        row['fitted']=row.pop('proxy')
        row['fitted_attachments_only']=row.pop('body')
        row['previous_shells']=old['proxy']
        row['mae_reduction_pct']=100*(1-row['fitted']['mean_absolute']/old['proxy']['mean_absolute'])


def run(folder):
    fit=re.sub(r'\s+','',FITTED.read_text(encoding='utf-8'))
    classic=re.sub(r'\s+','',CLASSIC.read_text(encoding='utf-8'))
    require(f'triangleCap={CAP},divisor={DIVISOR}' in fit and 'if(n*2>=size)n=simplify(true)' in fit
            and 'largeFaceIndices=3u*(triangleCap/4u)' in fit
            and 'std::max(8u,U32(nf)/3u)' in classic,'review current fitted policy')
    previous=json.loads(baseline.TARGET.read_bytes())
    gpu.TMP.mkdir(parents=True,exist_ok=True)
    with patch.dict(os.environ,TEMP=str(gpu.TMP),TMP=str(gpu.TMP)), tempfile.TemporaryDirectory(dir=gpu.TMP) as tmp:
        src=gpu.stages(Path(tmp))
        glsl={k:sha(s.encode()) for k,s in src.items()}
        require(glsl==previous['glsl_sha256'],'receiver shaders changed since baseline')
        poses,selection_stats=prepare(folder)
        device=baseline.Device(src)
        try:
            rows,aggregate=baseline.measure(device,folder,poses)
            device_name=device.ctx['get_string'](0x1F01).decode()
            gl=device.ctx['get_string'](0x1F02).decode()
        finally:
            device.close()
    for row,old in zip(rows,previous['poses'],strict=True):
        for name in ('tick','side','full_triangles','in_range_pixels','facing_pixels','point_faces_used'):
            require(row[name]==old[name],'changed baseline '+name)
        row['fitted_triangles']=row.pop('proxy_triangles')
        compare(row,old)
    for side in ('front','back'):
        compare(aggregate[side],previous['aggregate'][side])
    files=(Path(__file__),Path(baseline.__file__),Path(gpu.__file__),Path(crowd.__file__),
           proxy_reduce.SOURCE,proxy_reduce.SOURCE.with_suffix('.cpp'),baseline.TARGET,FITTED,CLASSIC)
    return dict(device=device_name,gl=gl,glsl_sha256=glsl,
                source_sha256={p.name:sha(p.read_bytes()) for p in files},
                attachment_triangle_cap=CAP,attachment_divisor=DIVISOR,classic_divisor=3,
                selection=selection_stats,aggregate=aggregate,poses=rows,
                scope=[
                    'Six recorded poses of one local wearer. Same full-detail front and back receivers and recorded admitted point lamps as proxy-self.json.',
                    'Previous shells are read from proxy-self.json after checking GLSL hashes, receiver counts and creator reference means.',
                    'Warm-cache approximation only. No cold build scheduling, live traversal, memory eviction, frame timing or viewer wiring test.',
                    'CPU packet order and original vertex offsets determine attachment admission. Captured nonzero-alpha attachment parts stand in for loaded viewer meshes.',
                    'proxy_reduce.simplify renumbers referenced vertices locally in first-reference order before reduction. Native indices, stride and tie decisions can differ.',
                    'Per-face safe reduction targets max(8,n//16) for attachments. Retry spatial reduction at half size or larger. A valid topology result above a quarter of the attachment cap gets one spatial retry at that share. Skip tiny, irreducible or over-budget parts.',
                    'Classic reduction selects max(8,n//3) once per recorded topology, then reuses indices with current posed vertices. The attachment cap excludes classic geometry.',
                    'All nonzero-base-alpha triangles are opaque and two sided. No baked alpha, BRDF, light intensity, other objects, contact shadows or receiver offsets.',
                    'Visibility errors are absolute fractions per receiver-light pair. Facing uses positive geometric N.L. The attachments-only variant retains classic receivers.'])


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    result=run(args.folder)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8')
    print(json.dumps(result['aggregate'],indent=2))
