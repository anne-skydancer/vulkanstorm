# SPDX-License-Identifier: GPL-3.0-or-later
"""Summarize private Tracy exports. Run with the directory, or --test alone.

Use zone_times > gpu.tsv and tracy-csvexport -u -f LABEL for the CPU labels
in EXPORTS. Replace spaces by '-' and colons by '_' in LABEL.csv. Keep the
whole 'proxy' prefix in proxy.csv. Use 'renderDeferredLighting -' for
local-cpu.csv. A sibling world.tracy supplies the digest. Optional proxy CPU
children are reported only when observed in the accepted display segment.
"""
import argparse
from collections import Counter, defaultdict
import csv
import json
from pathlib import Path

from demand_profile import (DISPLAY, PASS, LOCAL, GROUP, NS, EVIDENCE, digest,
                            containing, nonoverlap, groups, stats)
from replay import require

FTM, POSE, LAMP = 'FTM_FRAME', 'proxy pose and upload', 'proxy lamp'
DRAW, SHADOW = 'proxy depth and coverage', 'renderShadow'
LIGHT, GEOM = 'renderDeferredLighting', 'renderGeomDeferred'
EXPORTS = (DISPLAY, FTM, PASS, LOCAL, GROUP, 'proxy','local-cpu')
LAMP_GROUPS = ('local lights','projectors','fullscreen lights')
LIGHT_CPUS = tuple('renderDeferredLighting - '+name for name in LAMP_GROUPS)
CHILDREN = ('shadow simple','shadow alpha')
INCLUSIVE = ('Render','renderGeomPostDeferred','reflection manager update','alpha stochastic accumulation')
CPU = (PASS, LOCAL, GROUP, POSE, LAMP, *LIGHT_CPUS)
PROXY_CPU = {
    POSE: ('proxy wearer geometry','proxy crowd geometry','proxy range bounds','proxy geometry upload'),
    LAMP: ('proxy state save','proxy face submit','proxy state restore'),
}
OPTIONAL = tuple(name for labels in PROXY_CPU.values() for name in labels)
GPU = (SHADOW, GROUP, DRAW, LIGHT, GEOM, *CHILDREN, *LAMP_GROUPS, *INCLUSIVE)
BUCKETS = ('fixed_local', 'dynamic_local', 'other_shadow', 'proxy', 'lighting_excluding_proxy',
           'deferred_geometry', 'remaining')
BASELINE = '2642234b2c9d5d6b3e045b31ae87657ce9210b99e1e417f17a05d72ba8dbbfe8'


def read(folder):
    cpu, gpu = defaultdict(list), defaultdict(list)
    thread = None
    for label in EXPORTS:
        path = folder / (label.replace(' ', '-').replace(':', '_')+'.csv')
        with path.open(encoding='utf-8-sig', newline='') as f:
            for row in csv.DictReader(f):
                name = row['name']
                if name not in ((POSE, LAMP, *OPTIONAL) if label=='proxy' else LIGHT_CPUS if label=='local-cpu' else (label,)):
                    continue
                if name==DISPLAY and thread is None:
                    thread = row['thread']
                if row['thread']!=thread:
                    require(name not in (DISPLAY, FTM), 'ambiguous display thread')
                    continue
                a = int(row['ns_since_start'])
                cpu[name].append((a, a+int(row['exec_time_ns'])))
    labels = {k.encode():k for k in ('Frame', *GPU)}
    with (folder/'gpu.tsv').open('rb') as f:
        require(next(f).decode('utf-8-sig').split()==
                'name line cpu_start cpu_end gpu_start gpu_end'.split(), 'GPU schema')
        for line in f:
            name, _, rest = line.partition(b'\t')
            if name in labels:
                _, a, b, x, y = map(int, rest.split())
                gpu[labels[name]].append((a,b,x,y))
    for source, keys in [(cpu,(DISPLAY,FTM,*CPU)), (gpu,('Frame',*GPU))]:
        for k in keys:
            require(source[k], 'missing zone '+k)
            source[k].sort()
    for k in OPTIONAL:
        if k in cpu:
            cpu[k].sort()
    return cpu, gpu


def classify(frame, c, g):
    start, end = frame[2:]
    if len(c[POSE])!=1 or len(c[GROUP])!=1 or len(g[GROUP])!=1 or not g[LIGHT] or not g[GEOM]:
        return 'incomplete_scopes'
    if not nonoverlap(c[PASS]) or not nonoverlap(sorted(c[POSE]+c[LAMP])):
        return 'overlap_cpu'
    if any(not start<=x<=y<=end for rows in g.values() for _,_,x,y in rows):
        return 'outside_gpu_frame'
    a,b,p,q = g[GROUP][0]
    if containing(c[GROUP],a,b) is None:
        return 'unpaired_pose_group'
    # These three parent scopes are disjoint. The proxy is a child of
    # lighting, so remove exactly its GPU intervals from its parent's total.
    parents = sorted(v[2:] for k in (LIGHT,GEOM,SHADOW) for v in g[k])
    if not nonoverlap(parents) or not nonoverlap([v[2:] for v in g[DRAW]]):
        return 'overlap_gpu'
    lights = [v[2:] for v in g[LIGHT]]
    row = Counter(frame=end-start, deferred_geometry=sum(y-x for _,_,x,y in g[GEOM]),
                  pose_upload=c[POSE][0][1]-c[POSE][0][0], lamp_calls=len(c[LAMP]),
                  lamp_submission=sum(b-a for a,b in c[LAMP]), proxy_calls=len(g[DRAW]))
    for parent, labels in PROXY_CPU.items():
        children = []
        for label in labels:
            for a,b in c.get(label,()):
                if containing(c[parent],a,b) is None:
                    return 'unpaired_proxy_cpu_child'
                children.append((a,b))
                row[label] += b-a
                row[label+'_calls'] += 1
        if not nonoverlap(sorted(children)):
            return 'overlap_proxy_cpu_children'
    for a,b,x,y in g[DRAW]:
        if containing(c[LAMP],a,b) is None or containing(lights,x,y) is None:
            return 'unpaired_proxy'
        row['proxy'] += y-x
    row['lighting_excluding_proxy'] = sum(y-x for x,y in lights)-row['proxy']
    tags = Counter(containing(c[PASS],a,b) for a,b in c[LOCAL])
    if None in tags or any(n!=1 for n in tags.values()) or len(c[PASS])!=len(g[SHADOW]):
        return 'unpaired_shadow'
    categories = []
    for i,((l,r),(a,b,x,y)) in enumerate(zip(c[PASS],g[SHADOW])):
        if not l<=a<=b<=r:
            return 'unpaired_shadow'
        dynamic = containing(c[GROUP],l,r) is not None
        if dynamic and (not tags[i] or not p<=x<=y<=q):
            return 'unpaired_dynamic'
        label = 'dynamic_local' if dynamic else 'fixed_local' if tags[i] else 'other_shadow'
        row[label] += y-x
        row[label+'_calls'] += 1
        row[label+'_cpu'] += r-l
        categories.append(label)
    for child in CHILDREN:
        counts = Counter()
        for a,b,x,y in g[child]:
            i = containing(c[PASS],a,b)
            if i is None or not g[SHADOW][i][2]<=x<=y<=g[SHADOW][i][3]:
                return 'unpaired_shadow_child'
            row[categories[i]+' '+child] += y-x
            counts[i]+=1
        if any(counts[i]!=(2 if child=='shadow simple' else 1) for i in range(len(categories))):
            return 'incomplete_shadow_children'
    for k in INCLUSIVE:
        row[k] = sum(y-x for _,_,x,y in g[k])
    for label, scope in zip(LAMP_GROUPS,LIGHT_CPUS):
        windows = [v[2:] for v in g[label]]
        if not nonoverlap(windows) or not nonoverlap(c[scope]):
            return 'ambiguous_lighting_scope'
        row[label+'_cpu'] = sum(b-a for a,b in c[scope])
        row[label+'_gpu'] = sum(y-x for x,y in windows)
        row[label+'_proxy_cpu'] = sum(b-a for a,b in c[LAMP] if containing(c[scope],a,b) is not None)
        row[label+'_proxy_gpu'] = sum(y-x for _,_,x,y in g[DRAW] if containing(windows,x,y) is not None)
    if (sum(row[k+'_proxy_cpu'] for k in LAMP_GROUPS)!=row['lamp_submission'] or
        sum(row[k+'_proxy_gpu'] for k in LAMP_GROUPS)!=row['proxy']):
        return 'unclassified_lamp_pass'
    row['remaining'] = end-start-sum(y-x for x,y in parents)
    require(min(row.values())>=0 and sum(row[k] for k in BUCKETS)==end-start,'GPU accounting')
    return row


def join(cpu,gpu):
    displays, frames = cpu[DISPLAY], gpu['Frame']
    require(nonoverlap(displays) and nonoverlap(frames) and nonoverlap([r[2:] for r in frames]),
            'ambiguous frame boundaries')
    bad, accepted, rejected = {}, [], Counter()
    keys = (*CPU, *(k for k in OPTIONAL if cpu.get(k)))
    c = {k:groups(displays,cpu[k],bad,'cpu') for k in keys}
    g = {k:groups(displays,gpu[k],bad,'gpu') for k in GPU}
    owners = [containing(frames,a,b) for a,b in displays]
    uses = Counter(owners)
    for i,j in enumerate(owners):
        if j is None or uses[j]!=1 or frames[j][2]>=frames[j][3]:
            rejected['incomplete_frame'] += 1
        elif i in bad:
            rejected[bad[i]] += 1
        else:
            row = classify(frames[j], {k:c[k][i] for k in keys}, {k:g[k][i] for k in GPU})
            if isinstance(row,str):
                rejected[row] += 1
            else:
                accepted.append(row)
    require(len(accepted)+sum(rejected.values())==len(displays),'display accounting')
    return accepted, dict(displays=len(displays),gpu_frames=len(frames),accepted=len(accepted),rejected=rejected)


def distribution(times):
    return {k:v for k,v in stats(times).items() if k!='total'}


def fast_timer(spans):
    times = [b-a for a,b in spans]
    require(times and min(times)>0 and nonoverlap(spans),'invalid Fast Timer windows')
    return dict(frames=len(times), fps=round(len(times)*1000*NS/sum(times),4),
                within_40_ms=sum(t<=40*NS for t in times), at_least_100_ms=sum(t>=100*NS for t in times),
                ms=dict(**distribution(times),minimum=min(times)/NS,maximum=max(times)/NS))


def segment(rows):
    if not rows:
        return dict(displays=0)
    result = dict(displays=len(rows),
                calls={k:sum(r[k+'_calls'] for r in rows) for k in (*BUCKETS[:4],'lamp')},
                gpu_ms={k:distribution([r[k] for r in rows]) for k in ('frame',*BUCKETS)},
                cpu_ms={k:distribution([r[k] for r in rows]) for k in
                        ('pose_upload','lamp_submission','fixed_local_cpu','other_shadow_cpu')},
                nested_means_ms={key:distribution([r[key] for r in rows])['mean'] for key in
                    [*INCLUSIVE, *(k+' '+child for k in ('fixed_local','other_shadow') for child in CHILDREN),
                     *(k+suffix for k in LAMP_GROUPS for suffix in ('_cpu','_gpu','_proxy_cpu','_proxy_gpu'))]})
    # Subtract exact nanoseconds before rounding. Include all accepted displays
    # in the denominator, even when a particular child ran on only one of them.
    for parent, key in ((POSE,'pose_upload'),(LAMP,'lamp_submission')):
        calls = {label:sum(r[label+'_calls'] for r in rows) for label in PROXY_CPU[parent]}
        calls = {label:n for label,n in calls.items() if n}
        if not calls:
            continue
        total = sum(r[key] for r in rows)
        children = {label:sum(r[label] for r in rows) for label in calls}
        residual = total-sum(children.values())
        require(residual>=0, 'proxy CPU accounting')
        scale = len(rows)*NS
        result.setdefault('proxy_cpu_breakdown',{})[parent] = dict(
            parent_mean_ms=round(total/scale,5), residual_mean_ms=round(residual/scale,5),
            child_mean_ms={label:round(t/scale,5) for label,t in children.items()}, child_calls=calls)
    return result


def analyse(folder):
    cpu,gpu = read(folder)
    rows, quality = join(cpu,gpu)
    require(rows,'no complete GPU frames')
    trace = folder/'world.tracy'
    ftm = cpu[FTM]
    result = dict(spdx='GPL-3.0-or-later',trace_sha256=digest(trace) if trace.exists() else None,
                ftm=fast_timer(ftm),ftm_first_10s=fast_timer([r for r in ftm if r[0]-ftm[0][0]<10000*NS]),
                join=quality,observed=segment(rows),gpu_at_least_100_ms=segment([r for r in rows if r['frame']>=100*NS]),
                scope=['Completed Fast Timer scopes are independent of GPU windows. The first ten seconds use start offsets from the first completed scope.',
                       'GPU categories partition each frame. Other shadow covers renderShadow without a local marker. Proxy excludes lighting lookup.',
                       'Elapsed GPU scopes can include submission gaps. CPU overlaps GPU. Calls count zones, not unique lamps or wearers.',
                       'Nested means are inclusive. Proxy work is already in its parent. Shadow split by local marker.'])
    if 'proxy_cpu_breakdown' in result['observed']:
        result['scope'].append('Proxy CPU children and residuals average over all accepted displays in each segment. '
                               'Missing labels are omitted. Residual includes all parent time outside recorded children.')
    return result


def checks():
    c = {DISPLAY:[(10,95)],PASS:[(20,30)],LOCAL:[(22,23)],GROUP:[(31,35)],POSE:[(40,50)],LAMP:[(60,70)]}
    g = {'Frame':[(1,100,1000,1100)],SHADOW:[(21,29,1010,1030)],GROUP:[(32,34,1031,1033)],
         DRAW:[(62,68,1060,1070)],LIGHT:[(53,92,1050,1090)],GEOM:[(36,39,1035,1040)]}
    for label in CPU: c.setdefault(label,[])
    for label in GPU: g.setdefault(label,[])
    c[LIGHT_CPUS[0]]=[(55,75)]
    g[LAMP_GROUPS[0]]=[(56,74,1058,1072)]
    g['shadow simple']=[(23,24,1011,1014),(24,25,1014,1015)]
    g['shadow alpha']=[(26,28,1022,1029)]
    valid,_ = join(c,g)
    require(len(valid)==1 and [valid[0][k] for k in BUCKETS]==[20,0,0,10,30,5,35],'category split')
    require('proxy_cpu_breakdown' not in segment(valid),'invented proxy CPU measurements')
    wearer,crowd,bounds,upload = PROXY_CPU[POSE]
    save,submit,restore = PROXY_CPU[LAMP]
    nested = {**c, wearer:[(41,43)], crowd:[(43,44),(45,47)], bounds:[(44,45)], upload:[(48,49)],
              save:[(60,61)], submit:[(62,64),(64,67)], restore:[(68,69)]}
    detailed,_ = join(nested,g)
    require(len(detailed)==1, 'non-overlapping CPU children lost')
    scaled = [Counter({k:v if k.endswith('_calls') else v*NS for k,v in row.items()})
              for row in (detailed[0],valid[0])]
    split = segment(scaled)['proxy_cpu_breakdown']
    require(split[POSE]==dict(parent_mean_ms=10,residual_mean_ms=6.5,
            child_mean_ms={wearer:1,crowd:1.5,bounds:.5,upload:.5},
            child_calls={wearer:1,crowd:2,bounds:1,upload:1}) and
            split[LAMP]['child_mean_ms'][submit]==2.5 and split[LAMP]['residual_mean_ms']==6.5,
            'per-display child and residual means')
    partial = segment(join({**c,wearer:[(40,50)]},g)[0])['proxy_cpu_breakdown']
    require(set(partial)=={POSE} and set(partial[POSE]['child_mean_ms'])=={wearer},
            'missing optional CPU labels measured')
    for bad,reason in (({wearer:[(49,51)]},'unpaired_proxy_cpu_child'),
                       ({wearer:[(60,65)]},'unpaired_proxy_cpu_child'),
                       ({LAMP:[(60,70),(71,74)],submit:[(69,72)]},'unpaired_proxy_cpu_child'),
                       ({save:[(61,65)],submit:[(64,68)]},'overlap_proxy_cpu_children'),
                       ({crowd:[(41,44),(43,46)]},'overlap_proxy_cpu_children'),
                       ({restore:[(69,96)]},'crossing_cpu')):
        rejected,quality = join({**c,**bad},g)
        require(not rejected and quality['rejected']=={reason:1}, 'invalid proxy CPU child accepted')
    for source,label,entry in ((c,LOCAL,(24,25)),(g,DRAW,(72,74,1073,1075)),
                               (g,GEOM,(42,44,1060,1080)),(c,LAMP,(88,99))):
        source[label].append(entry)
        require(not join(c,g)[0],'invalid join accepted')
        source[label].pop()


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path,nargs='?')
    parser.add_argument('--record',action='store_true')
    parser.add_argument('--test',action='store_true')
    args = parser.parse_args()
    checks()
    if args.folder:
        result = analyse(args.folder)
        text = json.dumps(result,indent=2,allow_nan=False)+'\n'
        if args.record:
            require(result['trace_sha256']==BASELINE and result['join']['accepted']==1168 and
                    result['ftm']['frames']==1167 and not result['observed']['calls']['dynamic_local'],
                    'different proxy baseline')
            (EVIDENCE/'proxy-profile.json').write_text(text,encoding='utf-8',newline='\n')
        print(text,end='')
    elif args.test and not args.record:
        print('Proxy GPU split and invalid join controls passed')
    else:
        parser.error('specify an export directory or --test')
