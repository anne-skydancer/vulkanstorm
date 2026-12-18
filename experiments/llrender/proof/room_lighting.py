# SPDX-License-Identifier: GPL-3.0-or-later
"""Reproduce the original attended room's shadow-age and motion measurements."""
import argparse
from collections import Counter
import csv
from dataclasses import dataclass
from hashlib import sha256
from itertools import groupby
import json
import math
from pathlib import Path

from light_layouts import layouts, summarise
from motion_cost import FAST, LOW, TILE_CAP, TIME_CAP_MS, Work, median_p95, proxy
from replay import require
from tilt import trace

OUTPUT = Path(__file__).resolve().parents[1]/'evidence/room-lighting.json'
# This recording stays bound to its own release of the observer even when
# another geometry recorder is built and its startup evidence changes.
BUILD = dict(binary_sha256='8da419cd71dea0bd2777d209901837deb9f171c76bbc38c4c915741ff43cc0f9',
             world_vertex_sha256='5bbb38a2644540f1da709706822252aa4bdf9f4d57de519a4ac8f31ae6c2386c',
             filter_sha256='ecfbb2dd06bc9bfb5fd0bd86bc749640fe17bcceb7244a212a72c701516bac0d')
INPUT = {'angles.bin':'c094902259893a3e30346c56d2692de53d4746e367a2d95cbdda286dc5cfe723',
         'avatar.csv':'5bc7e3b6220a1b25ad92cdb031e36be4e5d24da5a15cf6a74571fae0c7faa0a9',
         'layouts.bin':'9428322bbf09828eaa73edc94e10e29cbf0a1d3d0b155ec7a442b8a17f07bef2'}
SITES = ('chest','pelvis','knee','control')
# Historical 5x5 patches only. These two examples share an anonymous
# projector. One-based display numbers were chosen after inspection.
PROJECTOR = 261
WINDOWS = {'knee':(2374,1,[2,0,1,2,0,1,2,0,1,2]),
           'chest':(2891,0,[1,2,0,1,0,1])}


@dataclass
class Face:
    i: int
    lamp: int
    point: bool
    solo: bool
    age: int
    delta: tuple
    static_change: bool

    @property
    def peak(self):
        return max(self.delta[:3],key=abs)


def load(folder):
    session = json.loads((folder/'session.json').read_bytes())
    require(session['capture']=='room' and all(session[k]==v for k,v in BUILD.items()),
            'different observer or shaders')
    packets = {k:(folder/'packets'/k).read_bytes() for k in INPUT}
    require({k:sha256(v).hexdigest() for k,v in packets.items()}==INPUT,'different light recording')
    frames = list(trace(packets['angles.bin']))
    clocks = [round(f['start_steady_ms']*10000) for f in frames]
    require(all(f['local_mode']=='pool' for f in frames) and
            all(a<b for a,b in zip(clocks,clocks[1:])), 'unexpected light path or clock')
    captures = {i for i,f in enumerate(frames) if f['sample']}
    require([frames[i]['sample'] for i in sorted(captures)]==list(range(6,18)),'world sample alignment')

    # Validate the layout clock, submitted tile family, face and size against
    # the actual light pass. Preserve no lamp positions, timestamps or names.
    by_display = groupby(csv.DictReader(packets['avatar.csv'].decode('ascii').splitlines()),
                         lambda row:int(row['display']))
    display,rows = next(by_display)
    work,faces,targets = {},[],{}
    sequences = {site:[] for site in WINDOWS}
    fields = ('frame','due','ran','ms','cap_skips','static_wait','ready')
    for d,_,_,lamps in layouts(packets['layouts.bin'],frames):
        if display!=d:
            continue
        i = d-1
        state = None
        seen,ranges,stale = set(),{},Counter()
        for r in rows:
            values = tuple(r[k] for k in fields)
            require(state is None or state==values,'inconsistent own budget')
            state = values
            key = int(r['lamp'])
            require(key not in seen,'duplicate lamp')
            seen.add(key)
            if not key:
                require(r['ready']==r['measured']==r['sites']=='0','nonempty placeholder')
                continue
            require(r['consumed']==r['measured']==r['ready']=='1' and r['sites']=='15',
                    'expected all four sites in this recording')
            point,cell = r['point']=='1',int(r['face'])
            fov,aspect,sizes = lamps[point,key]
            require(sizes[cell]==int(r['size']),'probe and submitted face disagree')
            if not point:
                ranges[key] = float(r['range_m'])
            age = int(r['age'])
            require(age>=0 and r['cause']==('static_wait' if age else 'current'),'unexpected age or cause')
            if age:
                stale[r['cause']]+=1
            channels = {c:tuple(float(r[c+'_'+s]) for s in SITES)
                        for c in ('pre','post','live','fresh','static')}
            require(all(math.isfinite(x) for v in channels.values() for x in v),'nonfinite reading')
            # The main target is sampled once per display and repeated on
            # each lamp row. Check this before summing lamp differences.
            target = int(r['frame']),channels['pre'],channels['post']
            require(targets.setdefault(i,target)==target,'inconsistent main light samples')
            delta = tuple(a-b for a,b in zip(channels['fresh'],channels['live']))
            solo = r['previous']==r['current']=='1'
            faces.append(Face(i,key,point,solo,age,delta,channels['static'][:3]!=channels['live'][:3]))
            for site,(first,face,ages) in WINDOWS.items():
                if not first<=d<first+len(ages):
                    continue
                j = SITES.index(site)
                if key==PROJECTOR:
                    require(cell==face and not point and solo and fov==3.0 and aspect==1 and
                            sizes==dict.fromkeys(range(5),512),'changed selected projector')
                    sequences[site].append((d,age,*(channels[c][j] for c in ('pre','post','live','fresh')),delta[3]))
                elif site=='chest':
                    require(delta[j]==0,'another measured lamp changed in chest example')
        _,_,ran,elapsed,denied,waiting,ready = state
        require(0 not in seen or len(seen)==1,'mixed placeholder')
        work[i] = Work(ready=='1',int(ran),float(elapsed),int(denied),int(waiting),ranges,stale)
        display,rows = next(by_display,(None,None))
    require(display is None,'unpaired avatar records')
    layout = summarise(packets['layouts.bin'],frames)
    return clocks,captures,work,faces,targets,sequences,dict(counts=layout['counts'],ratios=layout['ratios'])


def describe(faces):
    values = [f.peak for f in faces]
    return dict(faces=len(faces),changed_faces=sum(bool(x) for x in values),
                changed_displays=len({f.i for f in faces if f.peak}),
                above_0p01=sum(abs(x)>.01 for x in values),
                above_0p01_displays=len({f.i for f in faces if abs(f.peak)>.01}),
                peak_abs=round(max(map(abs,values)),10),
                control_changed=sum(bool(f.delta[3]) for f in faces),
                control_peak_abs=round(max(abs(f.delta[3]) for f in faces),12))


def variation(values, adjacent):
    jumps = [abs(values[i]-values[i-1]) for i in adjacent]
    return dict(total_variation=round(math.fsum(jumps),10),max_adjacent_jump=round(max(jumps),10))


def historical_patches(faces,targets):
    # One row per tested lamp per display. Keep the largest single-lamp
    # error and the signed sum distinct. Several lamps may cancel or add.
    by_display = {i:list(group) for i,group in groupby(faces,lambda f:f.i)}
    adjacent = [i for i in targets if i-1 in targets]
    result = {}

    def absolute(values):
        x = [abs(v) for v in values]
        return dict(count=len(x),changed=sum(bool(v) for v in x),above_0p01=sum(v>.01 for v in x),
                    sum_abs=round(math.fsum(x),12),peak_abs=round(max(x),12))

    for j,site in enumerate(SITES):
        net = {i:math.fsum(f.delta[j] for f in group) for i,group in by_display.items()}
        post = {i:t[2][j] for i,t in targets.items()}
        estimated = {i:post[i]+net[i] for i in targets}
        result[site] = dict(
            lamp_display=absolute(f.delta[j] for f in faces),
            distinct_lamps_changed=len({f.lamp for f in faces if f.delta[j]}),
            distinct_lamps_above_0p01=len({f.lamp for f in faces if abs(f.delta[j])>.01}),
            display_largest_lamp=absolute(max(abs(f.delta[j]) for f in group)
                                          for group in by_display.values()),
            display_net=absolute(net.values()),
            measured_post=variation(post,adjacent),estimated_post=variation(estimated,adjacent))
    return dict(scope='Historical patches at projected mChest, mPelvis and mKneeLeft, plus the lateral control. '
                      'There is no avatar mask, surface identity or full-back coverage. A patch can move '
                      'across surfaces. Genuine lighting changes contribute to variation.',
                method='One lamp per row per display. The display maximum takes the largest absolute '
                       'delta. Net uses the signed sum over all tested lamps before taking its absolute value. '
                       'Estimated post adds that signed sum to the measured post-light target. '
                       'Total variation sums absolute jumps between consecutive measured display IDs only.',
                tested_lamps=len({f.lamp for f in faces}),adjacent_displays=len(adjacent),
                nonconsecutive_viewer_frames=sum(targets[i][0]!=targets[i-1][0]+1 for i in adjacent),
                sites=result)


def selected(site,sequence,targets):
    first,face,ages = WINDOWS[site]
    d,age,pre,post,live,fresh,control = zip(*sequence)
    require(list(d)==list(range(first,first+len(ages))) and list(age)==ages and
            all(targets[n-1][0]==targets[first-1][0]+n-first for n in d) and not any(control),
            'incomplete sequence, age mismatch or changing control')
    require(all((l==0 if a else l==f) and f>0 for a,l,f in zip(age,live,fresh)),
            'selected age-linked dropout changed')
    estimated = [round(p+f-l,10) for p,f,l in zip(post,fresh,live)]
    series = dict(pre=pre,post=post,live=live,fresh=fresh,estimated_post=estimated)
    spans = {k:round(max(v)-min(v),10) for k,v in series.items()}
    return dict(displays=[d[0],d[-1]],site=site,age=age,solo=True,face=face,
                anonymous_projector=PROJECTOR,
                **({'all_other_measured_chest_deltas_zero':True} if site=='chest' else {}),
                fov_radians=3.0,aspect=1,all_five_sizes=512,control_peak_abs=0,
                **series,span=spans,estimated_span_reduction=round(1-spans['estimated_post']/spans['post'],6),
                variation={k:variation(v,range(1,len(d))) for k,v in series.items()},
                scope='Historical joint patch selected after inspection. Only the tested face is replaced. '
                      'Estimated post = post + fresh - live assumes linear addition. '
                      'The estimate precedes forward alpha and tone mapping and is not a displayed image.')


def cadence(clocks,work,captures,stale):
    # Attribute start-to-next-start elapsed time to the display doing the work.
    dt = {i:(clocks[i+1]-clocks[i])/10000 for i in work if i+1<len(clocks)}
    category = {i:proxy(i,250,clocks,work)[0] for i in dt}
    changed = {f.i for f in stale if f.peak}
    large = {f.i for f in stale if abs(f.peak)>.01}

    def group(indices):
        values = [dt[i] for i in indices]
        if not values:
            return dict(intervals=0)
        return dict(intervals=len(values),median_p95_ms=median_p95(values),
                    aggregate_hz=round(len(values)*1000/math.fsum(values),3),
                    over_40ms=sum(x>40 for x in values),over_30fps_budget=sum(x>1000/30 for x in values),
                    screen_reads=sum(work[i].read for i in indices),
                    stale_displays=sum(bool(work[i].stale) for i in indices),
                    changed_displays=len(indices & changed),above_0p01_displays=len(indices & large))

    def partition(indices):
        return dict(all=group(indices),**{k:group({i for i in indices if category[i]==k})
                                        for k in ('fast','quiet','intermediate','unknown')})

    regular = dt.keys()-captures
    rapid = {i for i in regular if category[i]=='fast'}
    return dict(window_ms=250,accepted_ms=[150,350],common_projectors_min=3,
                fast_at_least_two_m_s=FAST,quiet_all_at_most_m_s=LOW,
                including_capture=partition(set(dt)),excluding_capture=partition(regular),
                capture_only=group(dt.keys() & captures),
                fast_after_last_capture=group({i for i in rapid if i>max(captures)}),
                fast_excluding_capture_sensitivity={str(w):group({i for i in regular
                    if proxy(i,w,clocks,work)[0]=='fast'}) for w in (150,500)})


def measure(folder):
    clocks,captures,work,faces,targets,sequences,layout = load(folder)
    current = [f for f in faces if not f.age]
    stale = [f for f in faces if f.age]
    pending = [w for w in work.values() if w.stale]
    require(current and not any(any(f.delta) for f in current),'age-zero control drift')
    require(pending and all(w.ran==TILE_CAP and w.elapsed<TIME_CAP_MS and not w.denied and w.waiting
                            for w in pending),'unexpected stale scheduling path')
    return dict(spdx='GPL-3.0-or-later',build=BUILD,input_sha256=INPUT,
                scope='Original attended room. Linear luminance of 5 by 5 patches. Each face counts once '
                      'at its largest absolute fresh minus live delta across chest, pelvis and left knee. '
                      'above_0p01 uses 0.01 as a reporting threshold only.',
                main_displays=len(clocks),diagnostic_displays=len(work),reads=sum(w.read for w in work.values()),
                capture_displays=sorted(i+1 for i in captures),layouts=layout,
                current=describe(current),stale=describe(stale),
                stale_by_site={s:dict(changed=sum(bool(f.delta[j]) for f in stale),
                                      peak_abs=round(max(abs(f.delta[j]) for f in stale),12))
                               for j,s in enumerate(SITES)},
                stale_by_age={str(age):describe([f for f in stale if f.age==age])
                              for age in sorted({f.age for f in stale})},
                stale_by_family={k:describe([f for f in stale if f.point==point])
                                 for k,point in [('projector',False),('point',True)]},
                stale_by_membership={k:describe([f for f in stale if f.solo==solo])
                                     for k,solo in [('solo',True),('mixed_or_unknown',False)]},
                current_changed_without_dynamic_avatars=sum(f.static_change for f in current),
                scheduler=dict(tile_cap=TILE_CAP,elapsed_cap_ms=TIME_CAP_MS,
                               tile_cap_displays=sum(w.ran>=TILE_CAP for w in work.values()),
                               elapsed_cap_displays=sum(w.elapsed>=TIME_CAP_MS for w in work.values()),
                               dynamic_skip_displays=sum(w.denied>0 for w in work.values()),
                               stale_displays=len(pending),all_stale_static_wait_at_tile_cap=True,
                               stale_dynamic_skips=sum(w.denied for w in pending),
                               stale_own_elapsed_ms_median_p95=median_p95([w.elapsed for w in pending]),
                               stale_own_elapsed_ms_max=max(w.elapsed for w in pending),
                               stale_queue_median_p95=median_p95([w.waiting for w in pending])),
                historical_patches=historical_patches(faces,targets),
                selected=selected('knee',sequences['knee'],targets),
                selected_chest=selected('chest',sequences['chest'],targets),
                cadence=cadence(clocks,work,captures,stale),
                limits=['The single-face probe keeps adjacent faces and transmission unchanged. '
                        'Joint projections can land on clothing or unrelated geometry.',
                        'A mixed layout records submitted sizes. It cannot locate a visible seam.',
                        'The static queue count includes serviced tiles. Only primary denials increment cap_skips.',
                        'Intervals between consecutive cull starts require diagnostics on the first display. '
                        'Excluding geometry samples leaves packed probe work, streaming and driver waits.',
                        'Chest-to-projector distance changes are a motion proxy. Animation can affect them.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    result = json.dumps(measure(args.folder),indent=2,allow_nan=False)+'\n'
    if args.record:
        OUTPUT.write_text(result,encoding='utf-8',newline='\n')
    require(OUTPUT.read_text(encoding='utf-8')==result,'light aggregate changed')
    print('PASS. Verified room lighting, age controls, budget, projector sequence and cadence.')
