# SPDX-License-Identifier: GPL-3.0-or-later
"""Split a direct viewer Tracy capture into local fixed, local dynamic and other shadow passes."""
import argparse
from bisect import bisect_right
from collections import Counter, defaultdict
import csv
import hashlib
import io
import json
from pathlib import Path
import subprocess

from replay import require
from shadow_cost import cpu, summary


def intervals(exporter, path, label):
    rows = [(int(a),int(b)) for a,b,_ in cpu(exporter,path,label)]
    require(rows and all(a<=b for a,b in rows) and
            all(r[1]<=s[0] for r,s in zip(rows,rows[1:])),f'bad {label} windows')
    return rows


def owner(windows,a,b):
    i = bisect_right(windows,(a,1<<63))-1
    return i if i>=0 and a<=b<=windows[i][1] else None


def report(path,exporter,gpu):
    display = intervals(exporter,path,'df Display')
    pose = intervals(exporter,path,'current pose shadow groups')
    local = intervals(exporter,path,'separate body shadow casters')
    passes = intervals(exporter,path,'LLPipeline::renderShadow')
    # Both local passes dispatch a separate geometry mask. Only the dynamic
    # pass runs inside the current-pose group on a direct, unrecorded launch.
    tags = Counter(owner(passes,a,b) for a,b in local)
    require(None not in tags and max(tags.values())==1,'unpaired local pass markers')
    calls,frames = defaultdict(list),[]
    gpu_data = subprocess.check_output([gpu,path],timeout=150)
    for row in csv.DictReader(io.StringIO(gpu_data.decode('utf8',errors='replace')),delimiter='\t'):
        if row['name'] not in ('Frame','renderShadow'):
            continue
        a,b,start,end = (int(row[k]) for k in ('cpu_start','cpu_end','gpu_start','gpu_end'))
        if row['name']=='Frame':
            frames.append((a,b,start,end))
        else:
            calls[owner(passes,a,b)].append((start,end))
    per_display = defaultdict(list)
    for j,(a,b) in enumerate(passes):
        index = owner(display,a,b)
        if index is None:
            continue
        dynamic = owner(pose,a,b) is not None
        require(not dynamic or j in tags,'dynamic pass missing local marker')
        kind = 'dynamic' if dynamic else 'fixed' if j in tags else 'other'
        per_display[index].append((kind,b-a,calls[j]))
    results = []
    rejected = Counter()
    for i,(l,r) in enumerate(display):
        frame = [(start,end) for a,b,start,end in frames if a<=l<r<=b and start<end]
        batch = per_display[i]
        if len(frame)!=1 or not batch or sum(l<=a<b<=r for a,b in pose)!=1:
            rejected['frame_or_group']+=1
            continue
        if any(len(zones)!=1 for _,_,zones in batch):
            rejected['unmatched_gpu_pass']+=1
            continue
        start,end = frame[0]
        record = Counter(display_cpu=r-l,frame_gpu=end-start,passes=len(batch))
        last = start
        # Compare GPU times only to GPU times. The enclosing CPU marker
        # provides the join, never an offset between CPU and GPU clocks.
        for kind,cost,[(a,b)] in batch:
            if not last<=a<=b<=end:
                rejected['overlap_or_outside_frame']+=1
                break
            record[kind]+=1
            record[kind+'_cpu']+=cost
            record[kind+'_gpu']+=b-a
            record['shadow_gpu']+=b-a
            last=b
        else:
            results.append(record)
    require(results and sum(rejected.values())+len(results)==len(display),'no complete displays')
    labels = ('fixed','dynamic','other')
    with path.open('rb') as f:
        digest = hashlib.file_digest(f,'sha256').hexdigest()
    def stats(key):
        return summary([r[key] for r in results])
    def counts(key):
        import numpy as np
        items = [r[key] for r in results]
        return dict(total=sum(items),minimum=min(items),median=float(np.median(items)),maximum=max(items))
    return dict(spdx='GPL-3.0-or-later',trace_sha256=digest,displays=len(display),matched=len(results),
                excluded=dict(rejected),passes={k:counts(k) for k in ('passes',*labels)},
                display_cpu_ms=stats('display_cpu'),frame_gpu_ms=stats('frame_gpu'),
                shadow_gpu_ms=stats('shadow_gpu'),cpu_ms={k:stats(k+'_cpu') for k in labels},
                gpu_ms={k:stats(k+'_gpu') for k in labels},
                scope='Direct GL 4.6 run, recording disabled. Counts are renderShadow calls, '
                      'not distinct lamps, triangles or GL draw calls. Fixed includes updated '
                      'world objects. Tracy affects timing. CPU and GPU spans can overlap. '
                      'No visual, movement or fixed redraw cause attribution.')


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('trace',type=Path)
    parser.add_argument('--exporter',required=True,type=Path)
    parser.add_argument('--gpu',required=True,type=Path)
    parser.add_argument('--out',required=True,type=Path)
    args = parser.parse_args()
    result = report(args.trace,args.exporter,args.gpu)
    args.out.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(result['matched'],'matched of',result['displays'],'displays',result['excluded'],result['passes'])
