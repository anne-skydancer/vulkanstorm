# SPDX-License-Identifier: GPL-3.0-or-later
"""Screen-space changes in one closed M1WA session. Retain no pixels or coordinates."""
import argparse
from collections import Counter
from hashlib import sha256
import json
import math
from pathlib import Path

from motion_cost import median_p95
from replay import require
from tilt import trace

# Descriptive cuts, not an acceptance test for a human observer.
MIN_PIXELS = 64
MIN_IOU = .70
MAX_FLAG_TURNOVER = .10
MIN_AREA = .15
MIN_AGREEMENT = .80
MAX_STEP_M = .25
MAX_TURN_DEG = 10
MAX_INTERVAL_MS = 250
EXAMPLES = 8


def fraction(num,den):
    return round(num/den,6) if den else None


def clock_rows(data):
    for frame in trace(data):
        yield dict(start=frame['start_steady_ms'],eye=frame['eye_step_m'],
                   yaw=frame['yaw_deg'],pitch=frame['pitch_down_deg'],held=frame['same_camera'],
                   surface=(frame['surface_w'],frame['surface_h']),sample=bool(frame['sample']))


def join(rows,clocks):
    last = 0
    for row in rows:
        d = row['display']
        require(last<d<=len(clocks),'invalid display join')
        last = d
        clock = clocks[d-1]
        require(clock['surface']==(row['width'],row['height']),'light and avatar surfaces disagree')
        row['clock'] = clock
        row['control_drift'] = bool(not row['refreshed_faces'] and row['whole']['paired'] and
                                    row['whole']['paired']['mean_abs']!=0)


def coverage(rows,key):
    selected = [r for r in rows if key=='whole' or r['view']=='back']
    regions = [(r,r[key]) for r in selected if r[key] and r[key]['visible']]
    paired = [(r,z['paired']) for r,z in regions if z['paired']]
    no_refresh = [p for r,p in paired if not r['refreshed_faces']]
    # Same-pose comparisons have no inter-frame motion gate. Include every
    # paired display, even when it cannot be used for a temporal estimate.
    by_budget = Counter()
    for r,p in paired:
        time_limit = r['elapsed_own_ms']>=4.5
        tile_limit = r['ran']>=24
        bucket = ('tile_and_time' if time_limit else 'tile') if tile_limit else (
                  'time' if time_limit else 'neither')
        by_budget[bucket] += p['brighter']+p['darker']
    def area(item):
        return item[1]['brighter']+item[1]['darker']
    ranked = sorted(paired,key=area,reverse=True)
    widest = []
    for r,p in ranked[:EXAMPLES]:
        if not (p['brighter']+p['darker']):
            break
        widest.append(dict(display=r['display'],visible=r[key]['visible'],
                           opaque=p['pixels'],brighter=p['brighter'],darker=p['darker'],
                           fraction=p['area_fraction'],overlap=p['overlap_above'],
                           measured_lamps=r['measured_lamps'],skipped_lamps=r['skipped_lamps'],
                           refreshed_faces=r['refreshed_faces'],capped=bool(r['capped']),
                           ran=r['ran'],elapsed_own_ms=r['elapsed_own_ms']))
    return dict(view_displays=len(selected),visible_displays=len(regions),
                visible_pixels=sum(z['visible'] for _,z in regions),
                opaque_pixels=sum(z['opaque'] for _,z in regions),
                overlap_pixels=sum(z['overlap'] for _,z in regions),
                paired_displays=len(paired),paired_pixels=sum(p['pixels'] for _,p in paired),
                displays_with_skips=sum(r['skipped_lamps']>0 for r,_ in regions),
                affected_displays=sum(area(item)>0 for item in paired),
                area_at_least={str(pct):sum(p['area_fraction']>=pct/100 for r,p in paired)
                               for pct in (1,5,10,15,25,50,75)},
                changed_pixels_by_budget=dict(by_budget),widest_same_pose=widest,
                brighter_with_refresh=sum(p['brighter'] for r,p in paired if r['refreshed_faces']),
                darker_with_refresh=sum(p['darker'] for r,p in paired if r['refreshed_faces']),
                no_refresh=dict(displays=len(no_refresh),pixels=sum(p['pixels'] for p in no_refresh),
                                changed_displays=sum(p['mean_abs']!=0 for p in no_refresh),
                                above_threshold=sum(p['brighter']+p['darker'] for p in no_refresh)))


def gate(a,b,key,allow_fast=False):
    """Return one exclusion per transition. Every exclusion breaks an open run."""
    if b['display']!=a['display']+1:
        return 'display_gap'
    if a['clock']['surface']!=b['clock']['surface']:
        return 'resize'
    t = b['temporal']
    if not t:
        return 'unobserved'
    require(t['previous']==a['display'] and t['viewer_frame_step']==b['frame']-a['frame'],
            'wrong temporal predecessor')
    if t['viewer_frame_step']!=1:
        return 'viewer_frame_gap'
    u,v = a['clock'],b['clock']
    if not 0<v['start']-u['start']<=MAX_INTERVAL_MS:
        return 'time_gap'
    if key=='torso' and (a['view']!='back' or b['view']!='back'):
        return 'outside_rear_view'
    if a['view']!=b['view']:
        return 'view_change'
    if not a[key] or not b[key]:
        return 'no_projection'
    if not a[key]['visible'] or not b[key]['visible']:
        return 'no_visible_area'
    if not t['shared'] or t['intersection_over_union']<MIN_IOU:
        return 'mask_turnover'
    if t['changed_flags']>MAX_FLAG_TURNOVER*t['shared']:
        return 'opacity_turnover'
    yaw = abs(math.remainder(v['yaw']-u['yaw'],360))
    if not allow_fast and (v['eye']>MAX_STEP_M or math.hypot(yaw,v['pitch']-u['pitch'])>MAX_TURN_DEG):
        return 'large_camera_step'
    diff = t['forward' if key=='whole' else 'torso_forward']
    if not diff or diff['pixels']<MIN_PIXELS:
        return 'small_intersection'
    shared = diff['pixels']
    union = a[key]['visible']+b[key]['visible']-shared
    require(0<shared<=min(a[key]['visible'],b[key]['visible']) and
            0<=diff['brighter']+diff['darker']<=shared,'invalid shared area')
    if shared<MIN_IOU*union:
        return 'zone_turnover'
    return None


def paired_change(a,b,key):
    """Compare temporal changes on the same opaque intersection before forward alpha."""
    t = b['temporal']
    prefix = 'torso_' if key=='torso' else ''
    pre,actual,estimated = (t[prefix+k] for k in ('pre_opaque','post_opaque','estimated_post_opaque'))
    if a['control_drift'] or b['control_drift']:
        return 'control_drift',None
    if a['skipped_lamps'] or b['skipped_lamps']:
        return 'skipped_lamps',None
    if not actual or not estimated:
        return 'unmeasured',None
    if not a['refreshed_faces'] and not b['refreshed_faces']:
        return 'no_refresh',None
    require(pre['pixels']==actual['pixels']==estimated['pixels'],'unequal opaque temporal samples')
    return 'paired',dict(pixels=actual['pixels'],pre_local=pre['brighter']+pre['darker'],
                         measured=actual['brighter']+actual['darker'],
                         estimated=estimated['brighter']+estimated['darker'],
                         measured_mean_abs=actual['mean_abs'],estimated_mean_abs=estimated['mean_abs'])


def reductions(events):
    pairs = [e['post_opaque'] for e in events if e['post_opaque']]
    before = sum(x['measured'] for x in pairs)
    after = sum(x['estimated'] for x in pairs)
    measured = math.fsum(x['measured_mean_abs']*x['pixels'] for x in pairs)
    estimated = math.fsum(x['estimated_mean_abs']*x['pixels'] for x in pairs)
    return dict(status=dict(Counter(e['pair_status'] for e in events)),
                opaque_pixels=sum(x['pixels'] for x in pairs),
                pre_local_above=sum(x['pre_local'] for x in pairs),
                measured_above=before,estimated_above=after,
                area_reduction=fraction(before-after,before),
                absolute_change_reduction=fraction(measured-estimated,measured),
                fewer_pixels=sum(x['estimated']<x['measured'] for x in pairs),
                more_pixels=sum(x['estimated']>x['measured'] for x in pairs))


def outside(delta,sign,threshold):
    if delta is None:
        return 'unavailable'
    if abs(delta)<=threshold:
        return 'small'
    return 'same_direction' if sign*delta>0 else 'opposite_direction'


def study(rows,key,threshold,allow_fast=False):
    excluded = Counter()
    eligible,events,reversals = [],[],[]
    ambiguous = 0
    onset = None
    for a,b in zip(rows,rows[1:]):
        reason = gate(a,b,key,allow_fast)
        if reason:
            excluded[reason]+=1
            onset = None
            continue
        # Also evaluate all usable transitions to avoid selecting only
        # cases where the original forward signal already varies strongly.
        status,pair = paired_change(a,b,key)
        eligible.append(dict(pair_status=status,post_opaque=pair))
        t = b['temporal']
        diff = t['forward' if key=='whole' else 'torso_forward']
        up,down = diff['brighter'],diff['darker']
        shared = diff['pixels']
        changed = up+down
        area = max(up,down)
        if changed<MIN_AREA*shared:
            continue
        if area<MIN_AREA*shared or area<MIN_AGREEMENT*changed:
            # A large but mixed change can hide a return.
            ambiguous+=1
            onset = None
            continue
        sign = 1 if up>down else -1
        clock = b['clock']
        event = dict(display=b['display'],direction='brighter' if sign>0 else 'darker',
                     pixels=area,shared=shared,fraction=fraction(area,shared),
                     agreement=fraction(area,changed),mask_iou=round(t['intersection_over_union'],6),
                     camera_held=clock['held'],eye_step_m=clock['eye'],sample_interval=a['clock']['sample'],
                     interval_ms=round(clock['start']-a['clock']['start'],4),
                     outside=outside(t['outside_delta'],sign,threshold),outside_delta=t['outside_delta'],
                     pair_status=status,post_opaque=pair)
        events.append(event)
        if onset and onset['direction']!=event['direction']:
            # The first contrary change also starts a possible next run.
            reversals.append(dict(start=onset['display'],opposite=b['display'],
                                  direction=onset['direction'],steps=b['display']-onset['display'],
                                  duration_ms=round(clock['start']-started,4),
                                  smaller_edge_pixels=min(onset['pixels'],area),
                                  both_controls_small=onset['outside']==event['outside']=='small'))
            onset = None
        if onset is None:
            onset,started = event,clock['start']

    durations = [e['duration_ms'] for e in reversals]
    return dict(coverage=coverage(rows,key),excluded=dict(excluded),usable_transitions=len(eligible),
                mixed_large_changes=ambiguous,broad_changes=len(events),
                directions=dict(Counter(e['direction'] for e in events)),
                outside_control=dict(Counter(e['outside'] for e in events)),
                camera_held=sum(e['camera_held'] is True for e in events),
                at_least_half_shared=sum(2*e['pixels']>=e['shared'] for e in events),
                opaque_estimate=reductions(events),all_usable_opaque_estimate=reductions(eligible),
                reversals=len(reversals),immediate_reversals=sum(e['steps']==1 for e in reversals),
                duration_ms_median_p95=median_p95(durations),
                duration_ms_max=max(durations,default=None),
                broadest=sorted(events,key=lambda e:(-e['pixels'],-e['fraction']))[:EXAMPLES],
                broadest_reversals=sorted(reversals,key=lambda e:-e['smaller_edge_pixels'])[:EXAMPLES])


def analyse(folder,output=None):
    """Use only the completed M1WA summary and its session's angle clock."""
    folder = Path(folder)
    raw = (folder/'whole/report.json').read_bytes()
    report = json.loads(raw)
    rows = report['displays']
    require(len(rows)==report['totals']['displays'],'incomplete whole-avatar report')
    angles = (folder/'packets/angles.bin').read_bytes()
    clocks = list(clock_rows(angles))
    join(rows,clocks)
    result = dict(spdx='GPL-3.0-or-later',report_sha256=sha256(raw).hexdigest(),
                  whole_sha256=report['input_sha256'],angles_sha256=sha256(angles).hexdigest(),
                  main_displays=len(clocks),observed_displays=len(rows),missing_displays=len(clocks)-len(rows),
                  cuts=dict(linear_luma=report['threshold'],min_shared_pixels=MIN_PIXELS,
                            min_mask_iou=MIN_IOU,max_changed_flags_fraction=MAX_FLAG_TURNOVER,
                            min_one_direction_area=MIN_AREA,min_agreement=MIN_AGREEMENT,
                            max_eye_step_m=MAX_STEP_M,max_turn_deg=MAX_TURN_DEG,max_interval_ms=MAX_INTERVAL_MS),
                  whole=study(rows,'whole',report['threshold']),
                  back_projection=study(rows,'torso',report['threshold']),
                  including_fast_camera={name:study(rows,key,report['threshold'],True)
                      for name,key in [('whole','whole'),('back_projection','torso')]},
                  limits=['The cuts describe screen-space changes. Motion, occlusion and changing lighting can '
                          'change the same pixels. The projected rear torso cannot identify a back surface.',
                          'Area ranks the number of shared forward pixels changing in the dominant direction. '
                          'Agreement is among pixels beyond the luma cut. The outside control uses a clipped '
                          'mean over a changing mask and can miss local changes.',
                          'The including_fast_camera series removes only the eye displacement and camera turn '
                          'cuts. The full same-pose series has no motion cut in either report.',
                          'Duration spans main cull starts from the first broad change to its next opposite '
                          'within an uninterrupted eligible sequence. Reversals can share endpoints. '
                          'They do not require a return to the same level or the same surface.',
                          'Each section compares estimated and measured changes on its own shared opaque pixels '
                          'before forward shading. Only measured lamps contribute. Refresh counts include attempted '
                          'work before culling. Skips and drifting no-refresh controls exclude estimates.'])
    target = Path(output) if output is not None else folder/'whole/events.json'
    target.parent.mkdir(parents=True,exist_ok=True)
    pending = target.with_suffix(target.suffix+'.partial')
    pending.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8')
    pending.replace(target)
    return result


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--output',type=Path)
    args = parser.parse_args()
    result = analyse(args.folder,args.output)
    for key in ('whole','back_projection'):
        part = result[key]
        print(key,part['broad_changes'],'broad changes,',part['reversals'],'observed reversals.')
