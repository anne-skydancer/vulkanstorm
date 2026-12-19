# SPDX-License-Identifier: GPL-3.0-or-later
"""Reduce the private 19 December resident capture into anonymous measurements.

Use the same exports as grid_profile.py, plus timing.json, memory.jsonl
(Windows process counters), projector-counters.log and extended.log (later
viewer counters). The latter is a separate interval without Tracy.
"""
import argparse
from collections import Counter, defaultdict
from datetime import datetime
import json
from pathlib import Path
import re

import grid_profile as grid
import proxy_admission
import shadow_work
from replay import require

TARGET = grid.EVIDENCE/'resident-profile.json'
TRACE = 'a9da2848deeb5e22d81c6e22e3b9d9fea18e625a9f44e40ca42b108d079aba03'
TAGS = ('ProxyCasterV1', 'VirtualCoverageV1', 'ResidentPagesV1', 'ShadowWorkV1', 'CasterReuseV1')
DENSE = 8192**2*24
SLAB = 2176**2*12


def integer_fields(line):
    tokens = line.split(' : ', 1)[1].split()[1:]
    fields = {k:int(v) for k,v in (token.split('=') for token in tokens)}
    require(len(fields) == len(tokens) and fields['frames'] == 64, 'malformed counter block')
    return fields


def blocks(lines, start, stop):
    # Viewer times have only whole-second precision. Require both the
    # preceding and current report in the window, separately for each meter.
    groups = defaultdict(list)
    for line in lines:
        if start <= line[:19] < stop:
            for tag in TAGS:
                if ' : '+tag+' frames=' in line:
                    groups[tag].append(line)
    require(set(groups) == set(TAGS) and min(map(len,groups.values())) >= 2, 'missing meters')
    for key, rows in groups.items():
        require([r[:19] for r in rows] == sorted(r[:19] for r in rows), 'nonmonotonic meter')
        groups[key] = rows[1:]
    proxy, coverage, resident, work, reuse = (groups[tag] for tag in TAGS)
    require(len(coverage) == len(resident) == len(work) == len(reuse), 'partial shadow meter')
    p, c = Counter(), Counter()
    for line in proxy:
        p.update(proxy_admission.parse_proxy(line))
    require(p['submitted'] and p['ownFaces'], 'missing avatar work')
    readings = []
    for a,b,w,r in zip(coverage,resident,work,reuse,strict=True):
        require(a[:19] == b[:19], 'mismatched coverage and storage reports')
        cov, mem, old = map(integer_fields, (a,b,r))
        require(not any(v for k,v in old.items() if k != 'frames'), 'detailed rigged work returned')
        require(0 <= mem['slabs'] <= cov['peakSlabs'] <= 61 and
                mem['committedBytes'] == DENSE + mem['slabs']*SLAB, 'unexpected page commitments')
        require(shadow_work.decode(w)['frames'] == 64, 'incomplete work block')
        readings.append(mem)
        c.update({k:v for k,v in cov.items() if k != 'peakSlabs'})
    t = shadow_work.summarize(work)
    return dict(window_utc=[start,stop], proxy_updates=p['frames'], coverage_updates=c['frames'],
                proxy_per_update={k:round(p[k]/p['frames'],5) for k in
                    ('bodies','lights','faces','ownFaces','prepared','submitted','pixels','poseMs','drawMs')},
                proxy_misses=p['misses'], coverage=dict(c), fixed_calls=t['fixed'], causes=t['causes'],
                repeated=t['repeats'], pre_repair_under=t['under'], detailed_calls=t['calls']['pose'],
                failed=t['failed'], fallback=t['fallback'], stale=t['stale'],
                storage_range={k:[min(v[k] for v in readings),max(v[k] for v in readings)] for k in
                    ('slabs','committedBytes','nvAvailableKiB','nvEvictions','nvEvictedKiB')})


def partition(folder, trace):
    # Verify alpha and all local light groups are disjoint before splitting
    # the lighting bucket. Face draws are nested inside the light groups.
    proxy = grid.proxy
    cpu, gpu = proxy.read(folder)
    extra, _ = grid.extra_zones(folder/'gpu.tsv')
    names = (*proxy.LAMP_GROUPS, *grid.ALPHA)
    bad = {}
    spans = {k:grid.groups(cpu[grid.DISPLAY],gpu[k] if k in gpu else extra[k],bad,'gpu')
             for k in names}
    require(not bad, 'crossing light or alpha interval')
    lighting = [r[2:] for r in gpu[proxy.LIGHT]]
    indices = [i for i,(a,b) in enumerate(cpu[grid.DISPLAY])
               if grid.containing(gpu['Frame'],a,b) is not None]
    require(len(indices)==trace['join']['accepted'], 'different populations')
    total = Counter()
    for i in indices:
        times = sorted(r[2:] for k in names for r in spans[k][i])
        require(grid.nonoverlap(times) and all(grid.containing(lighting,a,b) is not None for a,b in times),
                'lighting overlap or wrong parent')
        for k in names:
            total[k] += sum(y-x for _,_,x,y in spans[k][i])
    means = trace['observed']['gpu_ms']
    def elapsed(keys):
        return sum(total[k] for k in keys)/(len(indices)*grid.NS)
    result = {k:means[k]['mean'] for k in proxy.BUCKETS if k!='lighting_excluding_proxy'}
    result['stochastic_alpha'] = elapsed(grid.ALPHA)
    result['local_lights_excluding_proxy'] = elapsed(proxy.LAMP_GROUPS)-result['proxy']
    result['other_lighting'] = means['lighting_excluding_proxy']['mean'] - (
        result['stochastic_alpha'] + result['local_lights_excluding_proxy'])
    require(min(result.values())>=0 and abs(sum(result.values())-means['frame']['mean'])<.0001,
            'GPU accounting mismatch')
    return {k:round(v,5) for k,v in result.items()}


def reduce(folder):
    timing = json.loads((folder/'timing.json').read_bytes())
    pin = json.loads(TARGET.with_name('resident-startup.json').read_bytes())
    require(timing['binary']==pin['binary_sha256'] and timing['result']==0 and timing['seconds']==35,
            'unexpected build or capture')
    live = (folder/'projector-counters.log').read_text(encoding='utf-8-sig').splitlines()
    extra = (folder/'extended.log').read_text(encoding='utf-8-sig').splitlines()
    # Ignore the extra recording time while Tracy compresses and saves.
    first, last = '2026-12-19T11:19:39', '2026-12-19T11:20:13'
    require(timing['start'][:19]=='2026-12-19T11:19:38' and timing['finish'][:19]>=last,'clock bounds')
    require(any('ResidentPagesV1 direct depth+tint' in s and s[:19]<first for s in live),
            'single backing never enabled')
    trace = grid.analyse(folder)
    require(trace['trace_sha256']==TRACE and trace['join']['accepted']==546, 'wrong trace or population')
    slow = blocks(live, first, last)
    fast = blocks(extra, '2026-12-19T11:20:51', '2026-12-19T11:21:31')
    samples = defaultdict(list)
    for line in (folder/'memory.jsonl').read_text(encoding='utf-8-sig').splitlines():
        reading = json.loads(line)
        if first <= reading['utc'][:19] < last:
            samples[reading['type']].append((datetime.fromisoformat(reading['utc']),reading['MiB']))
    require(set(samples)=={'dedicated usage','shared usage','total committed'} and
            len({tuple(t for t,v in rows) for rows in samples.values()})==1, 'partial process readings')
    fps = [float(m[1]) for line in extra if '2026-12-19T11:20:51'<line[:19]<='2026-12-19T11:21:31'
           and (m:=re.search(r'display_stats : FPS: ([0-9.]+)',line))]
    require(len(fps)==4, 'missing later FPS reports')
    return dict(spdx='GPL-3.0-or-later',binary_sha256=timing['binary'],trace=trace,
                disjoint_gpu_ms=partition(folder,trace),
                during_trace=slow,later_viewer_log=fast,later_ten_second_fps=fps,
                windows_process_mib={k:dict(samples=len(rows),minimum=min(v for _,v in rows),
                    maximum=max(v for _,v in rows)) for k,rows in samples.items()},
                scope=['Two intervals in the same process. Only the first has GPU and CPU timings.',
                       'Independent complete 64-update blocks. Lights count nonempty proxy publications '
                       'across views, not unique lamps. Pre-repair demand is measured before publication.',
                       'Driver counters cannot identify individual allocations. Streaming, scene contents '
                       'and view can change. Coverage cannot establish visual quality.'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    result = reduce(args.folder)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    else:
        require(json.loads(TARGET.read_bytes())==result,'resident evidence changed')
    print(result['trace']['ftm'],result['later_ten_second_fps'])
