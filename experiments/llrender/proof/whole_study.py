# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a pixel-free summary of the in-world M1WA series and paired temporal controls."""
import argparse
from hashlib import sha256
import json
import math
from pathlib import Path
import struct

from replay import require
import whole_events as events
from motion_cost import median_p95
from light_layouts import layouts
from tilt import trace

EVIDENCE = Path(__file__).resolve().parents[1]/'evidence'
TARGET = EVIDENCE/'whole-avatar.json'


def excursion(a,b,c):
    """Distance of the middle value outside the interval spanned by its neighbours."""
    return max(0.,b-max(a,c),min(a,c)-b)


def levels(row,key):
    zone = row[key]
    p = zone['paired']
    return dict(pre=zone['pre_opaque_mean'],live=zone['post_opaque_mean'],
                estimated=zone['post_opaque_mean']+p['mean'],forward=zone['forward_mean'])


def triplets(rows,key,*,stable_masks=True):
    # Apply the same coverage gates to both treatments. No change in intensity,
    # direction or size of the shadow correction is required for admission.
    series = []
    for a,b,c in zip(rows,rows[1:],rows[2:]):
        if not b['temporal'] or not c['temporal']:
            continue
        if stable_masks and (events.gate(a,b,key,True) or events.gate(b,c,key,True)):
            continue
        if not all(r[key] and r[key]['paired'] and (key=='whole' or r['view']=='back') and
                   not (r['skipped_lamps'] or r['control_drift']) for r in (a,b,c)):
            continue
        values = [levels(r,key) for r in (a,b,c)]
        entry = dict(display=b['display'],**{s:excursion(*(v[s] for v in values)) for s in values[0]})
        series.append(entry)
    def counts(cut):
        def count(s):
            return sum(r[s]>=cut for r in series)
        return dict(pre=count('pre'),live=count('live'),estimated=count('estimated'),forward=count('forward'),
                    newly_above=sum(r['live']<cut<=r['estimated'] for r in series),
                    still_above=sum(min(r['live'],r['estimated'])>=cut for r in series))
    return dict(eligible=len(series),cuts={str(t):counts(t) for t in (.005,.01,.025,.05)},
                remaining=[r for r in series if r['estimated']>=.01])


def residuals(folder,series):
    """Keep anonymous distances and counts. Check every submitted layout against its display clock."""
    data = (folder/'packets/angles.bin').read_bytes()
    frames = list(trace(data))
    source = (folder/'packets/layouts.bin').read_bytes()
    centers = [v['display'] for v in series['remaining']]
    wanted = {d+offset for d in centers for offset in (-1,0,1)}
    by_display = {d:lamps for d,_,_,lamps in layouts(source,frames) if d in wanted}
    eyes = []
    records = []
    mutations = []
    for d in centers:
        # M1VT v1 origin and local eye. trace above checks the header, stride
        # and clock. Cross-check the displacement before retaining distances.
        def eye(display):
            base = 12+944*(display-1)
            return tuple(x+y for x,y in zip(struct.unpack_from('<3d',data,base+16),
                                             struct.unpack_from('<3f',data,base+56)))
        require(abs(math.dist(eye(d),eye(d-1))-frames[d-1]['eye_step_m'])<1e-5,'eye displacement')
        eyes.append(eye(d))
        prev,now,nxt = (by_display[j] for j in (d-1,d,d+1))
        common = prev.keys()&now.keys()&nxt.keys()
        changed = (prev.keys()|now.keys()|nxt.keys())-common
        resized = {k for k in common if prev[k][2]!=now[k][2] or now[k][2]!=nxt[k][2]}
        mutations.append(changed|resized)
        records.append(dict(display=d,elapsed_ms=frames[d-1]['elapsed_ms'],
                            eye_step_m=frames[d-1]['eye_step_m'],membership_changes=len(changed),
                            face_layout_changes=len(resized),shared_projectors=sum(not k[0] for k in common),
                            shared_points=sum(k[0] for k in common)))
    return dict(layouts_sha256=sha256(source).hexdigest(),centers=records,
                camera_diameter_m=round(max((math.dist(a,b) for a in eyes for b in eyes),default=0),4),
                common_layout_or_membership_changes=len(set.intersection(*mutations)) if centers else 0)


def example(rows,center):
    t0 = rows[0]['clock']['start']
    result = []
    for r in rows:
        if abs(r['display']-center)>2:
            continue
        e = dict(display=r['display'],elapsed_ms=round(r['clock']['start']-t0,4),
                 outside_mean=r['outside_mean'],ran=r['ran'],own_ms=r['elapsed_own_ms'],
                 attempted_refresh=r['refreshed_faces'],measured_lamps=r['measured_lamps'],
                 skipped_lamps=r['skipped_lamps'])
        for name,key in [('whole','whole'),('back_projection','torso')]:
            z = r[key]
            if z and z['paired'] and (key=='whole' or r['view']=='back'):
                p = z['paired']
                e[name] = dict(visible=z['visible'],opaque=p['pixels'],brighter=p['brighter'],
                               darker=p['darker'],fraction=p['area_fraction'],**levels(r,key))
        result.append(e)
    return result


def summarize(folder):
    expected = json.loads((EVIDENCE/'room-stream-startup.json').read_bytes())
    original = json.loads((folder/'session.json').read_bytes())
    identity = {k:original[k] for k in ('binary_sha256','world_vertex_sha256','filter_sha256')}
    require(all(v==expected[k] for k,v in identity.items()),'unqualified viewer')
    data = events.analyse(folder)
    report = json.loads((folder/'whole/report.json').read_bytes())
    rows,totals = report['displays'],report['totals']
    require(rows and data['missing_displays']==0 and totals['gaps']==0,'incomplete walk')
    clocks = list(events.clock_rows((folder/'packets/angles.bin').read_bytes()))
    events.join(rows,clocks)
    require(not any(r['control_drift'] for r in rows),'nonzero no-refresh control')
    require(all(bool(r['capped'])==(r['ran']>0 and (r['ran']>=24 or r['elapsed_own_ms']>=4.5))
                for r in rows),'unexpected budget thresholds')
    dt = [b['start']-a['start'] for a,b in zip(clocks,clocks[1:]) if not a['sample']]
    result = dict(spdx='GPL-3.0-or-later',build=identity,whole_sha256=data['whole_sha256'],
                  angles_sha256=data['angles_sha256'],main_displays=len(clocks),missing=data['missing_displays'],
                  totals=totals,thresholds=data['cuts'],elapsed_ms=round(clocks[-1]['start']-clocks[0]['start'],4),
                  capture_intervals_excluding_mesh=dict(count=len(dt),median_p95_ms=median_p95(dt),
                                                       aggregate_hz=round(1000*len(dt)/sum(dt),3)),
                  time_cap=sum(r['elapsed_own_ms']>=4.5 for r in rows),tile_cap=sum(r['ran']>=24 for r in rows),
                  limits=data['limits']+[
                      'Triplets compare full opaque regional means at three consecutive displays, allowing fast '
                      'camera movement. The wider series requires matching viewport and paired coverage only. '
                      'The stable-mask series also applies mask, time and continuity gates. Count the middle value when it '
                      'lies at least the cut outside the interval spanned by its neighbours. Windows can overlap. '
                      'Changing visible surfaces can affect means. Forward covers the full opaque and alpha union.',
                      'Estimated opaque luminance adds only the paired lamp delta to the observed post-light value. '
                      'This does not re-render the forward layers. Alpha-only pixels have no shadow attribution.',
                      'Layout changes count differences across either adjacent transition. A submitted lamp need '
                      'not contribute to the avatar. Camera positions are distinct from receiver positions.',
                      'Capture timing includes extra draws, atlas replay and readback. The run is not an FPS benchmark.'])
    for name,key in [('whole','whole'),('back_projection','torso')]:
        fast = data['including_fast_camera'][name]
        def compact(z):
            return {k:v for k,v in z.items() if k not in ('coverage','broadest','broadest_reversals')}
        result[name] = dict(coverage=fast['coverage'],including_fast_camera=compact(fast),
                            limited_camera_motion=compact(data[name]),stable_mask_triplets=triplets(rows,key),
                            triplets=triplets(rows,key,stable_masks=False))
    for group in ('triplets','stable_mask_triplets'):
        part = result['back_projection'][group]
        part['residual_check'] = residuals(folder,part)
    widest = result['whole']['coverage']['widest_same_pose'][0]['display']
    result['widest_same_pose_sequence'] = example(rows,widest)
    replay = json.loads((folder/'replay/replay.json').read_bytes())
    result['room'] = dict(rendered=replay['rendered'],world=[
        {k:f[k] for k in ('tick','triangles','controllers','resolved','textured_parts',
                           'missing_texture_parts','unknown_casters')} | dict(limited=f['issues']['limit'])
        for f in replay['frames']])
    return result


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    result = summarize(args.folder)
    output = json.dumps(result,indent=2,allow_nan=False)+'\n'
    if args.record:
        TARGET.write_text(output,encoding='utf-8',newline='\n')
    require(TARGET.read_text(encoding='utf-8')==output,'changed walk evidence')
    print('PASS. Verified whole-avatar walk, timing, same-pose coverage and temporal controls.')
