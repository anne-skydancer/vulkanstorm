# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify a closed scheduling walk without exporting pixels, locations or lamp IDs."""
import argparse
from collections import Counter
import csv
from hashlib import sha256
import io
import json
import math
from pathlib import Path

import numpy as np

from light_layouts import layouts
from motion_cost import median_p95
from replay import require
from tilt import trace
import whole_events as events
import whole_report as avatar
from whole_study import triplets


WARMUP = 5
MOVING_M_S = .30
WALK_MS = 180000
MAX_DRAWS = 6*24
COUNTERS = ('lamps','faces','selected','fallback','restored','draws','stale')
DETAIL = ('groups','invalid','rollbacks','by_time','by_count','churn')
SCENE = ('projectors','points','spot_tiles','point_tiles')


def schedule(data,count):
    if data is None:
        # A previous M1WA walk has no independent scheduler or timing phase.
        return [{'mode':'measure'} for _ in range(count)]
    reader = csv.DictReader(io.StringIO(data.decode('utf-8-sig')))
    fields = reader.fieldnames or []
    required = {'display','frame','mode','cpu_ms',*COUNTERS}
    require(required.issubset(fields) and len(fields)==len(set(fields)),'bad schedule header')
    detail = [k for k in DETAIL if k in fields]
    result = []
    for row in reader:
        require(None not in row and None not in row.values(),'short schedule row')
        require(int(row['display'])==len(result)+1,'missing or duplicate schedule display')
        require(row['mode'] in ('missing','measure','timing'),'unknown schedule mode')
        values = {k:int(row[k]) for k in ('frame',*COUNTERS,*detail)}
        cpu = float(row['cpu_ms'])
        gpu = float(row.get('gpu_ms',-1))
        require(row.get('full','0') in ('0','1'),'invalid scheduler mode flag')
        full = row.get('full')=='1'
        if result:
            require(full==result[0]['full'],'mixed scheduler modes')
        if full:
            require({'caster_visits','body_dispatches',*DETAIL}.issubset(fields),'short exhaustive header')
        require(min(values.values())>=0 and (full or values['draws']<=MAX_DRAWS) and
                math.isfinite(cpu) and cpu>=0 and math.isfinite(gpu),'invalid schedule counters')
        require(values['selected']+values['fallback']==values['faces'],'unaccounted requested faces')
        if len(detail)==len(DETAIL):
            rejected = values['invalid']+values['by_time']+values['by_count']
            failed = values['fallback']-rejected
            require(values['groups']<=values['selected'] and values['rollbacks']<=failed and
                    bool(values['rollbacks'])==bool(failed) and
                    values['groups']+values['rollbacks']<=values['lamps'],'inconsistent admission totals')
        result.append(dict(values,mode=row['mode'],full=full,cpu_ms=cpu,gpu_ms=gpu))
    require(len(result)==count,'schedule and angle counts disagree')
    return result


def read_avatar(path,plan):
    """Rebuild from raw measurements. Never combine a cached report with a new run."""
    rows = []
    previous = None
    last = unpaired = 0
    with path.open('rb') as stream:
        magic = stream.read(8)
        require(magic==b'M1WA\x01\0\0\0','unknown whole-avatar stream')
        digest = sha256(magic)
        while header:=stream.read(avatar.HEADER.size):
            f = avatar.decode(header,stream,digest)
            row = f.info
            d = row['display']
            require(last<d<=len(plan),'bad avatar display')
            last = d
            entry = plan[d-1]
            require(entry.get('frame',row['frame'])==row['frame'],'schedule and avatar frames disagree')
            if entry['mode']=='missing' and not row['measured_lamps'] and not row['skipped_lamps']:
                # Geometry can survive a startup display without a pool pass.
                unpaired += 1
                continue
            require(entry['mode']=='measure','avatar diagnostic in a non-measurement display')
            if all(k in entry for k in DETAIL):
                require(row['ran']==entry['selected'] and row['waiting']==entry['fallback'] and
                        row['capped']==bool(entry['by_time']+entry['by_count']) and
                        math.isclose(row['elapsed_own_ms'],entry['cpu_ms'],rel_tol=6e-6),
                        'scheduler totals disagree with diagnostic header')
            # Retain exact equality separately from the visible-area cut. Both
            # sums were rounded to half precision at the capture boundary.
            unequal = ((f.flags&1)!=0)&(f.values[:,avatar.FRESH]!=f.values[:,avatar.LIVE])
            row['whole'] = avatar.region(f)
            row['torso'] = avatar.region(f,f.torso) if f.torso is not None else None
            for key,mask in [('whole',unequal),('torso',None if f.torso is None else unequal&f.torso)]:
                if row[key] and row[key]['paired']:
                    row[key]['paired']['unequal'] = int(np.count_nonzero(mask))
            row['temporal'] = None
            if previous is not None and d==previous.info['display']+1 and f.size==previous.size:
                row['temporal'] = avatar.compare(previous,f)
            rows.append(row)
            previous = f
    return rows,digest.hexdigest(),unpaired


def scene(frames,data):
    previous = None
    for d,_,_,lamps in layouts(data,frames):
        frame = frames[d-1]
        frame['points'] = sum(k[0] for k in lamps)
        frame['projectors'] = len(lamps)-frame['points']
        frame['layout_change'] = previous is not None and previous!=lamps
        previous = lamps


def intervals(plan,frames):
    """One reason per timing display. Keep stalls, including very slow frames."""
    skipped = Counter()
    usable = []
    age = 0
    for i,(entry,frame) in enumerate(zip(plan,frames)):
        if entry['mode']!='timing':
            age = 0
            continue
        age += 1
        if i+1==len(plan):
            skipped['terminal']+=1
            continue
        after = frames[i+1]
        nxt = plan[i+1]
        dt = round(after['start_steady_ms']-frame['start_steady_ms'],4)
        if nxt['mode']!='timing':
            skipped['mode_change']+=1
        elif age<=WARMUP:
            skipped['warmup']+=1
        elif nxt['frame']!=entry['frame']+1:
            skipped['viewer_frame_gap']+=1
        elif frame['sample']:
            skipped['mesh_sample']+=1
        elif frame['local_mode']!='pool' or after['local_mode']!='pool':
            skipped['outside_pool']+=1
        elif (frame['surface_w'],frame['surface_h'])!=(after['surface_w'],after['surface_h']):
            skipped['resize']+=1
        elif dt<=0:
            skipped['no_elapsed_time']+=1
        else:
            speed = after['eye_step_m']*1000/dt
            require(math.isfinite(speed),'invalid eye speed')
            usable.append(dict(dt=dt,speed=speed,entry=entry,frame=frame,changed=after['layout_change'],
                               end=after['elapsed_ms']))
    scheduled = [r for r in usable if r['end']<=WALK_MS]
    return dict(excluded=dict(skipped),all=cadence(usable),
                planned_all=cadence(scheduled),
                planned_moving=cadence([r for r in scheduled if r['speed']>=MOVING_M_S]),
                moving=cadence([r for r in usable if r['speed']>=MOVING_M_S]),
                slower=cadence([r for r in usable if r['speed']<MOVING_M_S]))


def cost(entries):
    gpu = [e['gpu_ms'] for e in entries if e['gpu_ms']>=0]
    return dict(median_p95_cpu_ms=median_p95([e['cpu_ms'] for e in entries]),
                median_p95_gpu_ms=median_p95(gpu),gpu_samples=len(gpu),
                gpu_unavailable=len(entries)-len(gpu))


def cadence(rows):
    dt = [r['dt'] for r in rows]
    elapsed = math.fsum(dt)
    return dict(intervals=len(dt),elapsed_ms=round(elapsed,4),
                aggregate_fps=round(1000*len(dt)/elapsed,3) if elapsed else None,
                median_p95_ms=median_p95(dt),max_ms=max(dt,default=None),
                over_budget={str(fps):sum(t>1000/fps for t in dt) for fps in (25,30,35)},
                median_p95_m_s=median_p95([r['speed'] for r in rows]),
                **cost([r['entry'] for r in rows]),
                median_p95_work={k:median_p95([r['entry'][k] for r in rows])
                                 for k in (*COUNTERS,*DETAIL) if rows and k in rows[0]['entry']},
                median_p95_scene={k:median_p95([r['frame'][k] for r in rows]) for k in SCENE},
                layout_changes=sum(r['changed'] for r in rows))


def pairs(rows,key):
    changes = [r[key]['paired'] for r in rows if r[key] and r[key]['paired']]
    totals = avatar.pooled(changes)
    n = totals['paired_pixels']
    affected = sum(bool(x['brighter']+x['darker']) for x in changes)
    return dict(totals,unequal_pixels=sum(x['unequal'] for x in changes),
                unequal_displays=sum(x['unequal']>0 for x in changes),affected_displays=affected,
                affected_overlap_pixels=sum(x['overlap_above'] for x in changes),
                mean_abs=math.fsum(x['mean_abs']*x['pixels'] for x in changes)/n if n else None,
                median_p95_area_fraction=median_p95([x['area_fraction'] for x in changes]),
                median_p95_display_mean_abs=median_p95([x['mean_abs'] for x in changes]),
                area_at_least={str(pct):sum(x['area_fraction']*100>=pct for x in changes)
                               for pct in (1,5,10,25,50)})


def region(rows,key,dense):
    viewed = [r for r in rows if key=='whole' or r['view']=='back']
    visible = [r for r in viewed if r[key] and r[key]['visible']]
    complete = [r for r in visible if not r['skipped_lamps']]
    moving = [r for r in complete if r.get('camera_motion',False)]
    observed = events.study(rows,key,avatar.THRESHOLD,allow_fast=True)
    # Old budget flags and individual examples in events.coverage are specific
    # to the original scheduler. Aggregate paired areas independently.
    temporal = {k:v for k,v in observed.items() if k not in ('coverage','broadest','broadest_reversals')}
    def series(stable):
        result = triplets(rows,key,stable_masks=stable)
        result.pop('remaining')
        result['excluded'] = max(0,len(rows)-2)-result['eligible']
        return result
    controls = pairs([r for r in visible if not r['refreshed_faces']],key)
    refresh = pairs([r for r in complete if r['refreshed_faces']],key)
    subsets = (dict(omitted_without_skips=refresh,no_omission=controls) if dense
               else dict(refreshed_without_skips=refresh,no_refresh=controls))
    return dict(view_displays=len(viewed),visible_displays=len(visible),
                pixels={k:sum(r[key][k] for r in visible) for k in ('visible','opaque','alpha','overlap')},
                paired=pairs(visible,key),without_skips=pairs(complete,key),
                moving_without_skips=pairs(moving,key),
                **subsets,
                temporal=temporal,triplets=series(False),stable_mask_triplets=series(True))


def time_windows(rows,frames):
    """Keep the entire recording, including avatar loading and crowd occlusion."""
    windows = []
    for r in rows:
        bin_id = int(frames[r['display']-1]['elapsed_ms']//30000)
        if not windows or windows[-1]['start_s']!=bin_id*30:
            windows.append(dict(start_s=bin_id*30,displays=0,visible=0,moving_visible=0,
                                covered_pixels=0,alpha_only=0,paired_pixels=0,above_cut=0,
                                rear_pixels=0,rear_above_cut=0,unpaired_visible=0,skips=0))
        window = windows[-1]
        window['displays']+=1
        whole = r['whole']
        if not whole['visible']:
            continue
        window['visible']+=1
        window['moving_visible']+=int(r['camera_motion'])
        window['covered_pixels']+=whole['visible']
        window['alpha_only']+=whole['visible']-whole['opaque']
        window['skips']+=r['skipped_lamps']
        if whole['paired'] is None:
            window['unpaired_visible']+=1
        for region,pixels,changed in ((whole,'paired_pixels','above_cut'),
                                      (r['torso'] if r['view']=='back' else None,'rear_pixels','rear_above_cut')):
            if region and region['paired']:
                p = region['paired']
                window[pixels]+=p['pixels']
                window[changed]+=p['brighter']+p['darker']
    return windows


def analyse(folder):
    folder = Path(folder)
    packets = folder/'packets'
    angles = (packets/'angles.bin').read_bytes()
    layout = (packets/'layouts.bin').read_bytes()
    schedule_path = packets/'schedule.csv'
    csv_data = schedule_path.read_bytes() if schedule_path.exists() else None
    frames = list(trace(angles))
    scene(frames,layout)
    plan = schedule(csv_data,len(frames))
    modes = Counter(e['mode'] for e in plan)
    whole_path = packets/'whole.bin'
    if csv_data is not None and not whole_path.exists():
        # Preserve timing and the number of missing measurements. The CLI
        # still rejects a candidate without complete paired coverage.
        rows,digest,unpaired = [],None,0
    else:
        rows,digest,unpaired = read_avatar(whole_path,plan)
    events.join(rows,list(events.clock_rows(angles)))
    for r in rows:
        f = frames[r['display']-1]
        r['camera_motion'] = bool(f['dt_ms'] and f['eye_step_m']*1000>=MOVING_M_S*f['dt_ms'])
    dense = csv_data is not None
    drift = sum(r['control_drift'] for r in rows)
    if dense:
        # A zero omitted-face count still compares an independent redraw.
        # Preserve these errors in the same-pose series and triplets.
        for r in rows:
            r['control_drift'] = False
    measured = modes['measure']
    identity = {}
    if (folder/'session.json').exists():
        session = json.loads((folder/'session.json').read_bytes())
        for key in ('binary_sha256','world_vertex_sha256','filter_sha256'):
            if key in session:
                value = session[key]
                require(len(value)==64 and len(bytes.fromhex(value))==32,'invalid build digest')
                identity[key] = value
    work = {}
    for mode in ('measure','timing','missing'):
        selected = [(e,f) for e,f in zip(plan,frames) if e['mode']==mode]
        if not selected:
            continue
        work[mode] = dict(displays=len(selected),
                          pool_displays=sum(f['local_mode']=='pool' for _,f in selected),
                          mesh_samples=sum(bool(f['sample']) for _,f in selected),
                          median_p95_scene={k:median_p95([f[k] for _,f in selected]) for k in SCENE},
                          totals={k:sum(e[k] for e,_ in selected) for k in (*COUNTERS,*DETAIL)
                                  if k in plan[0]} if dense else None,
                          cost=cost([e for e,_ in selected]) if dense else None)
    stale = sum(e['stale'] for e in plan) if csv_data is not None else None
    windows = (dict(measurement_windows_30s=time_windows(rows,frames))
               if plan and plan[0].get('full') else {})
    return dict(spdx='GPL-3.0-or-later',build=identity,main_displays=len(frames),**windows,
                angles_sha256=sha256(angles).hexdigest(),layouts_sha256=sha256(layout).hexdigest(),
                schedule_sha256=sha256(csv_data).hexdigest() if csv_data is not None else None,
                whole_sha256=digest,measurement_only_baseline=csv_data is None,phases=work,
                stale_tiles=stale,stale_displays=sum(e['stale']>0 for e in plan) if stale is not None else None,
                measurement=dict(displays=len(rows),missing=measured-len(rows),
                                 ignored_missing_mode_rows=unpaired,
                                 gaps=sum(b['display']!=a['display']+1 for a,b in zip(rows,rows[1:])),
                                 views=dict(Counter(r['view'] for r in rows)),
                                 control_drift=drift,
                                 displays_with_skips=sum(r['skipped_lamps']>0 for r in rows),
                                 **{k:sum(r[k] for r in rows) for k in
                                    ('candidate_faces','refreshed_faces','measured_lamps','skipped_lamps')}),
                timing=intervals(plan,frames) if modes['timing'] else None,
                whole=region(rows,'whole',dense),back_projection=region(rows,'torso',dense),
                cuts=dict(linear_luma=avatar.THRESHOLD,moving_m_s=MOVING_M_S,warmup=WARMUP,planned_end_ms=WALK_MS,
                          min_shared_pixels=events.MIN_PIXELS,min_mask_iou=events.MIN_IOU,
                          max_changed_flags_fraction=events.MAX_FLAG_TURNOVER,
                          max_interval_ms=events.MAX_INTERVAL_MS),
                limits=['Timing uses consecutive timing-mode cull starts after each warmup. Camera '
                        'translation is a motion proxy. Scheduling CPU work excludes static rendering '
                        'and private replay. Long intervals remain in the cadence distribution. '
                        'Planned subsets include intervals ending within three minutes of the first cull.',
                        'Fresh minus live compares recorded lamp sums on opaque receivers before forward '
                        'alpha. Unequal counts any half-precision difference. Brighter and darker require '
                        'a change strictly above the linear cut. Skips limit lamp coverage.',
                        ('Dense replay also redraws selected faces. refreshed_faces counts attempted '
                         'omitted-face refreshes only. The temporal no_refresh bucket means neither '
                         'display attempted an omitted face. Triplets include those comparisons.'
                         if dense else 'The baseline can reuse current faces. Its no-refresh control '
                         'checks identical sums and attempted refreshes can be culled.'),
                        'The rear strip projects between pelvis and neck. Screen-space changes include '
                        'motion and occlusion. The projection cannot identify an anatomical surface.',
                        'Triplets count the regional middle mean outside both neighbours by at least the '
                        'cut. Estimates add the paired lamp delta to observed post-light luminance. '
                        'Forward uses the visible union. Both series exclude skips, baseline control drift '
                        'and missing display links. Stable masks also apply continuity and overlap cuts.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--output',type=Path)
    args = parser.parse_args()
    report = analyse(args.folder)
    text = json.dumps(report,indent=2,allow_nan=False)+'\n'
    if args.output:
        args.output.write_text(text,encoding='utf-8',newline='\n')
    else:
        print(text,end='')
    if not report['measurement_only_baseline']:
        require(report['stale_tiles']==0,'stale dynamic tiles in scheduler walk')
        require(report['whole']['without_skips']['paired_displays']>0,
                'no complete paired whole-avatar display')
