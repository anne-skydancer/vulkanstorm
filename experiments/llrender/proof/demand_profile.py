# SPDX-License-Identifier: GPL-3.0-or-later
"""Reprofile demand-first posing with existing Tracy exports, without a viewer.

Use --trace with a local .tracy file to create the exports in scratch space.
Run with --record to regenerate the anonymous baseline. For a fresh capture
pass its export directory, optionally --against ../evidence/demand-profile.json.
Use gpu.tsv from the GPU zone reader and tracy-csvexport -u -f LABEL world.tracy
for 'df Display', 'LLPipeline::renderShadow', 'separate body shadow casters',
'current pose shadow groups', 'llcomposite::' and optionally 'LLImageGL::readBackRaw'.
Replace spaces by '-' and ':' by '_' in filenames. Preserve the entire llcomposite:: prefix.
No per-display file is required. If present it is an independent cross-check.
The optional inside.log contains complete in-capture blocks only.
"""
import argparse
from bisect import bisect_right
from collections import Counter, defaultdict
import csv
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

import numpy as np
from replay import require
import composite_work
import shadow_work

EVIDENCE = Path(__file__).resolve().parents[1]/'evidence'
BASE = EVIDENCE.parents[2]/'reports/llrender/observations/20261219-050158-composite-tracy'
TARGET = EVIDENCE/'demand-profile.json'
DISPLAY = 'df Display'
PASS = 'LLPipeline::renderShadow'
LOCAL = 'separate body shadow casters'
GROUP = 'current pose shadow groups'
BEGIN = 'llcomposite::beginLights'
PREPARE = 'llcomposite::prepareLights'
POSE = 'llcomposite::Pass::pose'
DRAW = 'composite ground 512x8'
READ = 'LLImageGL::readBackRaw'
NS = 1_000_000


def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f,'sha256').hexdigest()


def containing(rows,a,b):
    k = bisect_right(rows,(a,1<<63))-1
    return k if k>=0 and a<=b<=rows[k][1] else None


def groups(displays,spans,bad,label):
    """Quarantine partial boundaries. A complete inter-display gap touches neither neighbour."""
    windows = defaultdict(list)
    for entry in spans:
        a,b = entry[:2]
        require(a<=b,'reversed CPU interval')
        index = containing(displays,a,b)
        windows[index].append(entry)
        if index is None:
            j = max(0,bisect_right(displays,(a,1<<63))-1)
            while j<len(displays) and displays[j][0]<b:
                if a<displays[j][1]:
                    bad[j] = 'crossing_'+label
                j += 1
    return windows


def nonoverlap(rows):
    return all(a[1]<=b[0] for a,b in zip(rows,rows[1:]))


def read(folder):
    cpu,gpu = defaultdict(list),defaultdict(list)
    thread = None
    for src in (DISPLAY,PASS,LOCAL,GROUP,'llcomposite::',READ):
        path = folder/(src.replace(' ','-').replace(':','_')+'.csv')
        if src==READ and not path.exists():
            continue
        with path.open(encoding='utf-8-sig',errors='replace',newline='') as f:
            for row in csv.DictReader(f):
                label = row['name']
                if label not in ((BEGIN,PREPARE,POSE) if src=='llcomposite::' else (src,)):
                    continue
                if thread is None and src==DISPLAY:
                    thread = row['thread']
                if label==DISPLAY:
                    require(thread==row['thread'],'ambiguous display thread')
                if row['thread']==thread:
                    a = int(row['ns_since_start'])
                    cpu[label].append((a,a+int(row['exec_time_ns'])))
    require(all(cpu[k] for k in (DISPLAY,PASS,LOCAL,GROUP,BEGIN)),'missing required CPU zones')
    for rows in cpu.values():
        rows.sort()
    require(nonoverlap(cpu[DISPLAY]) and all(a<b for a,b in cpu[DISPLAY]),'bad display order')
    labels = {s.encode():s for s in ('Frame','renderShadow',GROUP,DRAW)}
    with (folder/'gpu.tsv').open('rb') as f:
        require(next(f).decode('utf-8-sig').split()==
                'name line cpu_start cpu_end gpu_start gpu_end'.split(),'unexpected GPU table')
        for line in f:
            name,_,rest = line.partition(b'\t')
            if name in labels:
                _,a,b,x,y = rest.split()
                gpu[labels[name]].append(tuple(map(int,(a,b,x,y))))
    for rows in gpu.values():
        rows.sort()
    return cpu,gpu,READ in cpu


def one(display,frame,cpu,gpu):
    """Join only within this display, CPU stamps to CPU, GPU to GPU."""
    _,_,start,end = frame
    passes = cpu[PASS]
    if len(cpu[BEGIN])!=1 or len(cpu[GROUP])!=1 or len(gpu[GROUP])!=1 or not passes:
        return 'incomplete_scopes'
    if any(not nonoverlap(s) for s in (passes,cpu[POSE],cpu[LOCAL],gpu[DRAW],gpu['renderShadow'])):
        return 'overlap'
    # Baseline pose scopes are nested under beginLights. The demand build
    # returns from beginLights before traversing lights. prepareLights is
    # optional on no-demand displays and contains all subsequent pose calls.
    if len(cpu[PREPARE])>1 or (cpu[PREPARE] and cpu[BEGIN][0][1]>cpu[PREPARE][0][0]):
        return 'overlapping_preparation'
    if any(containing(cpu[PREPARE] or cpu[BEGIN],a,b) is None for a,b in cpu[POSE]):
        return 'pose_outside_preparation'
    if any(not start<=x<=y<=end for rows in gpu.values() for _,_,x,y in rows):
        return 'outside_gpu_frame'
    if len(gpu['renderShadow'])!=len(passes):
        return 'missing_or_extra_shadow_zone'
    if gpu[DRAW] and not cpu[POSE]:
        return 'missing_poses'
    tags = Counter(containing(passes,a,b) for a,b in cpu[LOCAL])
    if None in tags or any(n!=1 for n in tags.values()):
        return 'unpaired_local_marker'
    row = Counter(display=display[1]-display[0],frame=end-start)
    for k,out in [(BEGIN,'begin'),(PREPARE,'prepare'),(POSE,'pose'),(READ,'readback')]:
        row[out] = sum(b-a for a,b in cpu[k])
        row[out+'_calls'] = len(cpu[k])
    row['prep'] = row['begin']+row['prepare']
    row['prep_outside_pose'] = row['prep']-row['pose']
    a,b,p,q = gpu[GROUP][0]
    if containing(cpu[GROUP],a,b) is None:
        return 'unpaired_group'
    last = start
    for j,((l,r),(a,b,x,y)) in enumerate(zip(passes,gpu['renderShadow'])):
        if not (l<=a<=b<=r and last<=x<=y<=end):
            return 'unpaired_or_overlapping_pass'
        dynamic = containing(cpu[GROUP],l,r) is not None
        if dynamic and (not tags[j] or not p<=x<=y<=q):
            return 'unpaired_dynamic'
        kind = 'dynamic' if dynamic else 'fixed' if tags[j] else 'other'
        row[kind] += y-x
        row[kind+'_calls'] += 1
        last = y
    # Some auxiliary shadow passes follow lighting on the same display.
    timeline = sorted((x,y) for _,_,x,y in gpu['renderShadow']+gpu[DRAW])
    if not nonoverlap(timeline):
        return 'overlapping_gpu_scopes'
    for _,_,x,y in gpu[DRAW]:
        if y<=x:
            return 'invalid_composite_order'
        row['ground'] += y-x
        row['ground_calls'] += 1
    return row


def join(cpu,gpu):
    displays = cpu[DISPLAY]
    bad = {}
    c = {k:groups(displays,cpu[k],bad,'cpu') for k in (BEGIN,PREPARE,POSE,READ,PASS,LOCAL,GROUP)}
    g = {k:groups(displays,gpu[k],bad,'gpu') for k in ('renderShadow',GROUP,DRAW)}
    # An unpaired local marker outside all draws is common at capture start.
    # A marker that crosses a display boundary has already invalidated that display.
    outside = sum(containing(cpu[PASS],a,b) is None for a,b in c[LOCAL][None])
    frames = defaultdict(list)
    for frame in gpu['Frame']:
        a,b,x,y = frame
        if x>=y:
            continue
        j = bisect_right(displays,(a,-1))
        while j<len(displays) and displays[j][0]<b:
            if displays[j][1]<=b:
                frames[j].append(frame)
            j += 1
    uses = Counter(f for group in frames.values() for f in group)
    accepted,excluded = {},Counter()
    for i,window in enumerate(displays):
        if len(frames[i])!=1 or uses[frames[i][0]]!=1:
            excluded['incomplete_frame'] += 1
        elif i in bad:
            excluded[bad[i]] += 1
        else:
            result = one(window,frames[i][0],{k:v[i] for k,v in c.items()},{k:v[i] for k,v in g.items()})
            if isinstance(result,str):
                excluded[result] += 1
            else:
                accepted[i] = result
    require(accepted and len(accepted)+sum(excluded.values())==len(displays),'no complete matched displays')
    return accepted,dict(displays=len(displays),gpu_frames=len(gpu['Frame']),accepted=len(accepted),
                rejected=dict(excluded),outside_unpaired_local=outside)


def crosscheck(path,records):
    fields = dict(display='CPU Display',frame='GPU Frame',pose=POSE,begin=BEGIN,
                  dynamic='dynamic GPU',fixed='fixed GPU',other='other GPU',ground='GPU '+DRAW)
    fields.update({k+'_calls':name.removesuffix(' GPU')+' calls'
                   for k,name in fields.items() if k not in ('display','frame')})
    seen = set()
    with path.open(encoding='utf-8-sig',newline='') as f:
        for old in csv.DictReader(f):
            i = int(old['i'])
            require(i in records and i not in seen,'different or duplicate display')
            seen.add(i)
            for key,field in fields.items():
                # The old sparse export omits labels absent in every display.
                value = round(float(old.get(field,0))*(1 if key.endswith('_calls') else NS))
                require(value==records[i][key],'cross-check failed for '+field)
    require(seen==set(records),'incomplete prior export')
    return len(seen)


def stats(v):
    x = np.asarray(v,dtype='f8')/NS
    return dict(mean=round(float(x.mean()),5),p50=round(float(np.median(x)),5),
                p95=round(float(np.percentile(x,95)),5),total=round(float(x.sum()),5))


def segment(rows):
    if not rows:
        return dict(displays=0)
    return dict(displays=len(rows),with_poses=sum(r['pose_calls']>0 for r in rows),
        with_separate_prepare=sum(r['prepare_calls']>0 for r in rows),
        calls={k:sum(r[k+'_calls'] for r in rows) for k in ('pose','ground','dynamic','fixed','other')},
        cpu_ms={k:stats([r[k] for r in rows]) for k in ('display','prep','pose','prep_outside_pose')},
        gpu_ms={k:stats([r[k] for r in rows]) for k in ('frame','ground','dynamic','fixed','other')})


def bounds(rows):
    # A hindsight mask over the very same timestamps. No cross-walk matching,
    # synthetic CPU costs, per-lamp triangle scaling or frame-rate conversion.
    saved = [r['pose'] if not r['ground_calls'] else 0 for r in rows]
    removed = sum(r['pose_calls'] for r in rows if not r['ground_calls'])
    total = sum(r['pose_calls'] for r in rows)
    return dict(removed_pose_calls=removed,retained_pose_calls=total-removed,
                removed_pose_cpu_ms=stats(saved),
                retained_pose_cpu_ms=stats([r['pose']-s for r,s in zip(rows,saved)]),
                retained_prep_cpu_ms=stats([r['prep']-s for r,s in zip(rows,saved)]),
                whole_no_draw_prep_cpu_ms=stats([r['prep'] if not r['ground_calls'] else 0 for r in rows]),
                assumptions=[
                 'Conditional ceiling for skipping poses on displays with zero composite raster calls. '
                 'Keep every pose on displays with draws. Retain all other preparation, including uploads.',
                 'The whole-preparation figure includes posing and is a looser ceiling for these displays. '
                 'Some work must still run to determine demand.',
                 'Zero draws do not establish zero requests. The trace lacks per-person lamp intersections '
                 'and publication failure reasons per display. Actual avoidable work may be zero. '
                 'Extra pruning on displays with draws is unpriced.',
                 'Hold the recorded workload fixed. No allowance for new gate costs, topology warm-up '
                 'changes, waits or CPU and GPU overlap. These are elapsed scopes, not frame savings.'])


DEMAND = 'ShadowDemandV1 '
FIXED = 'FixedGuardV1 '
REJECTIONS = 'owner membership rigid special geometry material stream size'.split()
SCHEMA = {DEMAND:'frames faces beams rangeBlocks beamBlocks joins duplicateTriangles'.split(),
          FIXED:'frames ordinary ordinaryStable largeStable capacity rejected'.split()+REJECTIONS}


def block(tag, line):
    pairs = line.split(tag, 1)[1].split()
    try:
        row = {k:int(v) for k,v in (pair.split('=') for pair in pairs)}
    except ValueError:
        raise ValueError('malformed '+tag.strip()) from None
    require(len(pairs)==len(row) and row.keys()==set(SCHEMA[tag]) and
            min(row.values())>=0 and row['frames']==64, 'bad '+tag.strip()+' fields')
    if tag==FIXED:
        require(row['ordinaryStable']<=row['ordinary'] and
                sum(row[k] for k in REJECTIONS)==row['rejected'], 'inconsistent fixed guard')
    else:
        require(row['beams']<=row['faces'] and (row['beams'] or not row['beamBlocks']) and
                (row['joins'] or not row['duplicateTriangles']), 'inconsistent shadow demand')
    return Counter(row)


def counters(path):
    with path.open(encoding='utf-8',errors='replace') as f:
        lines = [s for s in f if any(k in s for k in (shadow_work.TAG,composite_work.TAG,*SCHEMA))]
    result = dict(scope='Separate log windows. No joining aggregate counts to Tracy frames or splitting '
                        'GPU milliseconds by lamp type. Delayed shader samples may cross block boundaries.')
    if any(shadow_work.TAG in s for s in lines):
        data = shadow_work.summarize(lines)
        result['detailed'] = {k:data[k] for k in ('frames','poses','fixed','integrity_failures','timed')}
    for tag,label in ((DEMAND,'detail_filter'),(FIXED,'fixed_guard')):
        records = [block(tag,s) for s in lines if tag in s]
        if records:
            total = Counter()
            for record in records:
                total.update(record)
            result[label] = dict(total)
    if any(composite_work.TAG in s for s in lines):
        data = composite_work.summary(lines)['totals']
        fields = ('frames planes posed incomplete ownPosed ownIncomplete ownLights lamps cubeMiss '
                  'published unsupported missing heightMiss noCaster pointDraws noCube volumeMiss '
                  'tileMiss poseMiss layerMiss pendingCaster pendingEmpty candidates requested').split()
        result['ground'] = {k:data[k] for k in fields if k in data}
        if 'candidates' in data:
            result['ground']['not_requested'] = data['candidates']-data['requested']
    return result


def rigged_control():
    """Earlier isolated six-pose result. Never multiply a single avatar by a crowd count."""
    path = EVIDENCE/'skin-cache.json'
    data = json.loads(path.read_bytes())
    ref = EVIDENCE/'reuse-skin.json'
    original = json.loads(ref.read_bytes())
    require(data['reference_sha256']==hashlib.sha256(ref.read_text(encoding='utf-8').encode()).hexdigest()
            and len(data['poses'])==len(original['poses'])==6,'changed skin-cache baseline')
    for a,b in zip(data['poses'],original['poses']):
        require(a['geometry_sha256']==b['geometry_sha256'] and a['depth_sha256']==b['depth_sha256'],
                'unmatched point geometry')
    return dict(source_sha256=digest(path),
                counts={k:data['summary'][k] for k in ('faces','submitted','world_mismatch','matrix_mismatch')},
                gpu_ms_p50_p95=data['gpu_ms_p50_p95'],
                scope='Earlier six poses of one avatar with retained point submissions. Feedback production '
                      'included. Opaque two-sided, no upload, no live submission. Neither cache reduced the '
                      'median here. World positions changed D32F output. Independent of composite CPU posing.')


def analyse(folder, trace=None):
    cpu,gpu,has_reads = read(folder)
    by_id,quality = join(cpu,gpu)
    quality['separate_prepare_scopes'] = sum(r['prepare_calls'] for r in by_id.values())
    control = trace.parent if trace is not None and trace.name=='world.tracy' else folder
    if (control/'per-display.csv').exists():
        quality['exact_prior_display_matches'] = crosscheck(control/'per-display.csv',by_id)
    rows = list(by_id.values())
    result = dict(spdx='GPL-3.0-or-later',join=quality,observed=segment(rows),
                  no_draw=segment([r for r in rows if not r['ground_calls']]),
                  with_draw=segment([r for r in rows if r['ground_calls']]),
                  same_display_pose_mask=bounds(rows),
                  gpu_over_500_ms=segment([r for r in rows if r['frame']>500*NS]),
                  earlier_rigged_control=rigged_control(),
                  interpretation=[
                    'Complete displays with one preparation and one current-pose group. '
                    'CPU submission intervals establish membership. GPU timestamps measure GPU durations.',
                    'Prep sums disjoint beginLights and prepareLights scopes. Light-list traversal '
                    'and requestComposite checks between them are not instrumented separately. '
                    'CPU pose is inside preparation. Detailed GPU renderShadow intervals are disjoint '
                    'from ground raster and resolve. Ground excludes the lighting lookup. '
                    'Calls count passes or pose invocations, not unique individuals or primitives.',
                    'Tracy affects timings. GPU intervals may include waits. A fresh capture can have '
                    'different movement, lighting and crowd load. No route matching is assumed.'])
    if has_reads:
        result['readbacks'] = dict(displays=sum(r['readback_calls']>0 for r in rows),
                                   elapsed_cpu_ms=stats([r['readback'] for r in rows]))
    if (control/'inside.log').exists():
        result['separate_log'] = counters(control/'inside.log')
    if trace is not None or (folder/'world.tracy').exists():
        result['trace_sha256'] = digest(trace or folder/'world.tracy')
    return result


def from_trace(trace):
    repo = EVIDENCE.parents[2]
    root = repo/'.fixture-tmp/m01'
    gpu = root/'zone-one/Release/zone_times.exe'
    exporter = repo/'build-vc180-m1/packages/bin/tracy-csvexport.exe'
    before = digest(trace)
    with tempfile.TemporaryDirectory(dir=root) as tmp:
        folder = Path(tmp)
        with (folder/'gpu.tsv').open('wb') as out:
            subprocess.run([gpu,trace],stdout=out,check=True,timeout=180)
        for label in (DISPLAY,PASS,LOCAL,GROUP,'llcomposite::',READ):
            name = label.replace(' ','-').replace(':','_')+'.csv'
            with (folder/name).open('wb') as out:
                subprocess.run([exporter,'-u','-f',label,trace],stdout=out,check=True,timeout=180)
        result = analyse(folder,trace)
        require(result['trace_sha256']==before,'trace changed while extracting')
        return result



def compare(prior,current):
    """Keep the repeat walk descriptive and expose workload changes with its timing."""
    def sample(result,key):
        row = result[key]
        n = row['displays']
        if not n:
            return dict(displays=0)
        return dict(displays=n,pose_calls=round(row['calls']['pose']/n,4),
                    detailed_calls=round(row['calls']['dynamic']/n,4),
                    draws=round(row['calls']['ground']/n,4),
                    prep_cpu_ms=row['cpu_ms']['prep']['mean'],pose_cpu_ms=row['cpu_ms']['pose']['mean'],
                    dynamic_gpu_ms=row['gpu_ms']['dynamic']['mean'],fixed_gpu_ms=row['gpu_ms']['fixed']['mean'])
    return {key:dict(previous=sample(prior,key),current=sample(current,key))
            for key in ('observed','no_draw','with_draw')}


def checks():
    for tag in SCHEMA:
        valid = tag+' '.join(f'{k}={64 if k=="frames" else 0}' for k in SCHEMA[tag])
        block(tag,valid)
        change = 'membership' if tag==FIXED else 'beams'
        for invalid in (valid+' frames=64',valid.replace(change+'=0',change+'=1'),
                        valid.replace('frames=64','frames=63')):
            try:
                block(tag,invalid)
            except ValueError:
                continue
            raise ValueError('accepted malformed shadow meter')
    # Two synthetic displays with independent clock domains, a capture-start
    # marker, a split preparation with a pose, and a no-demand early return.
    cpu = defaultdict(list,{DISPLAY:[(100,190),(200,290)],GROUP:[(101,125),(201,225)],
                           PASS:[(102,124),(202,224)],LOCAL:[(1,5),(107,110),(207,210)],
                           BEGIN:[(130,138),(230,238)],PREPARE:[(145,163)],POSE:[(152,160)]})
    gpu = defaultdict(list,{'Frame':[(90,199,900,1100),(200,300,1200,1400)],
                            GROUP:[(101,125,920,990),(201,225,1220,1290)],
                            'renderShadow':[(103,117,930,950),(203,217,1230,1250)],
                            DRAW:[(172,178,1010,1030)]})
    records,meta = join(cpu,gpu)
    require(meta['outside_unpaired_local']==1 and records[0]['prep']==26 and records[0]['pose']==8 and
            records[1]['prep']==8 and not records[1]['pose_calls'],'split preparation or boundary failure')
    for target,label,event in ((cpu,LOCAL,(129,131)),(cpu,LOCAL,(115,116)),(cpu,LOCAL,(98,101)),
                                (gpu,'renderShadow',(119,123,962,966)),(gpu,DRAW,(180,182,1090,1120))):
        target[label].append(event)
        require(list(join(cpu,gpu)[0])==[1],'unpaired, duplicate, or straddling scope accepted')
        target[label].pop()
    gpu['renderShadow'].pop()
    require(list(join(cpu,gpu)[0])==[0],'missing GPU partner accepted')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path,nargs='?')
    parser.add_argument('--trace',type=Path,help='read the raw profile using the local CPU and GPU exporters')
    parser.add_argument('--record',action='store_true',help='write baseline evidence only')
    parser.add_argument('--against',type=Path,help='prior summary for an unpaired post-walk comparison')
    args = parser.parse_args()
    checks()
    if args.trace and (args.folder or args.record):
        parser.error('specify --trace alone or with --against')
    args.folder = args.folder or BASE
    result = from_trace(args.trace) if args.trace else analyse(args.folder)
    if args.against:
        result['unpaired_means_per_display'] = compare(json.loads(args.against.read_bytes()),result)
    output = json.dumps(result,indent=2,allow_nan=False)+'\n'
    if args.record:
        require(args.folder.resolve()==BASE.resolve() and not args.against,'use stdout for fresh profiles')
        require(result.get('trace_sha256')=='87f2b4c557907db8cdba69b6bdd754a5e29ff899f940636eb64894610f868281'
                and result['join'].get('exact_prior_display_matches')==148
                and result['join']['outside_unpaired_local']==1,'different baseline trace')
        TARGET.write_text(output,encoding='utf-8',newline='\n')
    print(output,end='')


if __name__=='__main__':
    main()
