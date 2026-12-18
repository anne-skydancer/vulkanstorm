# SPDX-License-Identifier: GPL-3.0-or-later
"""Summarise the original four-site M1 capture without reading or exporting video.

Pass the private session folder. --record updates the anonymous evidence file.
The packed probe uses a different readback policy and is intentionally excluded.
"""
import argparse
from bisect import bisect_left
from collections import Counter
import csv
from dataclasses import dataclass
from hashlib import sha256
from itertools import groupby
import json
import math
from pathlib import Path
from statistics import median

from tilt import trace

EVIDENCE = Path(__file__).resolve().parents[1] / 'evidence'
TIME_CAP_MS = 4.5
TILE_CAP = 24
LOW = .02
FAST = .30


@dataclass
class Work:
    read: bool
    ran: int
    elapsed: float
    denied: int
    waiting: int
    ranges: dict
    stale: Counter


def check(ok, message):
    if not ok:
        raise ValueError(message)


def load(session):
    pinned = json.loads((EVIDENCE/'avatar.json').read_bytes())
    identity = json.loads((session/'session.json').read_bytes())
    check(identity['binary_sha256'] == pinned['diagnostic_sha256'] and
          all(identity[k] == pinned[k] for k in ('filter_sha256','world_vertex_sha256')),
          'Requires the original diagnostic and matching shaders')
    report = json.loads((session/'comparison.json').read_bytes())

    def packet(name):
        data = (session/'packets'/name).read_bytes()
        check(sha256(data).hexdigest() == report['input_sha256'][name], 'Capture changed after comparison')
        return data

    clocks, selections, same, eye = [], [], [], []
    for frame in trace(packet('angles.bin')):
        check(frame['local_mode'] == 'pool','Mixed light paths')
        clocks.append(round(frame['start_steady_ms']*10000))
        eye.append(frame['eye_step_m'])
        same.append(frame['same_camera'])
        selections.append(tuple(frame['spot_'+route+'_'+field]
                                for route in ['box','screen'] for field in ['members','params']))
    check(all(a < b for a,b in zip(clocks,clocks[1:])), 'Non-increasing cull start')
    work = {}
    reader = csv.DictReader(packet('avatar.csv').decode('ascii').splitlines())
    fields = ('frame','due','ran','ms','cap_skips','static_wait','ready')
    for display,rows in groupby(reader, lambda r:int(r['display'])):
        # Displays are one-based indices into the main camera trace. The
        # viewer frame number is a different counter and may skip values.
        i = display-1
        check(len(clocks)>i>=0 and i not in work, 'Unpaired or split display')
        state = None
        ranges,stale = {},Counter()
        for row in rows:
            values = tuple(row[k] for k in fields)
            check(state is None or values == state, 'Inconsistent per-display counters')
            state = values
            lamp = int(row['lamp'])
            if not lamp:
                check(not ranges and row['ready']=='0', 'Unexpected empty sample')
                continue
            check(lamp not in ranges and row['point']=='0', 'Expected one face per projector')
            check(row['ready'] in ('0','1') and row['measured']==row['ready'], 'Partial comparison')
            r = float(row['range_m'])
            check(math.isfinite(r) and r>=0,'Invalid range')
            ranges[lamp] = r
            if int(row['age'])>0:
                stale[row['cause']] += 1
        _,_,ran,elapsed,denied,waiting,ready = state
        ms = float(elapsed)
        check(math.isfinite(ms) and ms>=0, 'Invalid own-update clock')
        work[i] = Work(ready=='1',int(ran),ms,int(denied),int(waiting),ranges,stale)
    cov = report['coverage']
    check(len(work)==cov['displays'] and sum(w.read for w in work.values())==cov['ready'] and
          sum(len(w.ranges) for w in work.values())==cov['tested_faces'] and
          sum(len(w.ranges) for w in work.values() if w.read)==cov['measured_faces'] and
          sum(w.denied>0 for w in work.values())==cov['cap_displays'], 'Coverage mismatch')
    if 'stale_candidates' in cov:  # Older reports predate this field.
        check(sum(w.stale.total() for w in work.values())==cov['stale_candidates'], 'Age mismatch')
    return clocks,work,selections,same,eye


def proxy(i, window, clocks, work):
    # range_m is lamp origin to mChest. move_m compares mPelvis with the
    # last draw of a specific face and is zero by construction on fresh draws.
    # A common *time* interval avoids treating long readback frames as
    # faster motion merely because each frame covers more distance.
    target = clocks[i]-10000*window
    j = bisect_left(clocks,target,0,i)
    if j and abs(clocks[j-1]-target)<abs(clocks[j]-target):
        j -= 1
    span = (clocks[i]-clocks[j])/10000
    if not .6*window <= span <= 1.4*window or j not in work:
        return 'unknown',None
    first,last = work[j].ranges,work[i].ranges
    rates = sorted(abs(last[l]-first[l])*1000/span for l in first.keys() & last.keys())
    if len(rates)<3:
        return 'unknown',None
    if rates[-2]>=FAST:
        return 'fast',j
    if rates[-1]<=LOW:
        return 'quiet',j
    return 'intermediate',j


def median_p95(samples):
    if not samples:
        return None
    data = sorted(samples)
    x = .95*(len(data)-1)
    lo,hi = math.floor(x),math.ceil(x)
    return [round(median(data),4),round(data[lo]+(data[hi]-data[lo])*(x-lo),4)]


def scheduling(rows):
    # cap_skips counts dynamic picks denied at the gate. The secondary
    # own-avatar updates behind pending static redraws share the same timer
    # and may exit without incrementing that counter. ran covers both.
    causes = Counter()
    for w in rows:
        causes.update(w.stale)
    return dict(displays=len(rows),one_update=sum(w.ran==1 for w in rows),
                dynamic_cap_skips=sum(w.denied for w in rows),
                pending_static_displays=sum(w.waiting>0 for w in rows),
                stale_by_cause=dict(sorted(causes.items())),stale_displays=sum(bool(w.stale) for w in rows),
                own_elapsed_ms_median_p95=median_p95([w.elapsed for w in rows]))


def analyse(session):
    clocks,work,selections,same,eye = load(session)
    # Attribute start-to-next-start elapsed time to the display doing the work.
    # The terminal display contributes to coverage and scheduling only.
    dt = {i:(clocks[i+1]-clocks[i])/10000 for i in work if i+1<len(clocks)}
    motion = {i:proxy(i,250,clocks,work) for i in dt}

    def group(read, category=None):
        indices = [i for i in dt if work[i].read==read and
                   (category is None or motion[i][0]==category)]
        if not indices:
            return dict(displays=0)
        rows = [work[i] for i in indices]
        # Consecutive main cull starts for eye speed. Aggregate projector
        # selection fingerprints cannot certify an individual lamp is fixed.
        stable = sum(j is not None and all(s==selections[i] for s in selections[j:i])
                     for i in indices for j in [motion[i][1]])
        return dict(displays=len(rows),elapsed_s=round(math.fsum(dt[i] for i in indices)/1000,4),
                    start_interval_ms_median_p95=median_p95([dt[i] for i in indices]),
                    above_40ms=sum(dt[i]>40 for i in indices),
                    exact_held_view=sum(same[i] is True for i in indices),
                    eye_above_1m_s=sum(i>0 and eye[i]*1e7>clocks[i]-clocks[i-1] for i in indices),
                    stable_projector_selection_over_proxy=stable,
                    private_face_replays=sum(len(w.ranges) for w in rows),
                    own_updates_median_p95=median_p95([w.ran for w in rows]),
                    own_elapsed_ms_median_p95=median_p95([w.elapsed for w in rows]),
                    elapsed_at_least_cap=sum(w.elapsed>=TIME_CAP_MS for w in rows),
                    stale_candidates=sum(w.stale.total() for w in rows))

    sensitivity = []
    for window in (150,250,500):
        categories = {i:proxy(i,window,clocks,work)[0] for i in dt}
        fast = [work[i] for i in dt if categories[i]=='fast']
        sensitivity.append(dict(window_ms=window,fast=len(fast),fast_without_reads=sum(not w.read for w in fast),
                                unknown=sum(s=='unknown' for s in categories.values())))

    exhausted = [w for w in work.values() if w.elapsed>=TIME_CAP_MS]
    return dict(spdx='GPL-3.0-or-later',scope='Original diagnostic, complete closed session, projector candidates only.',
                coverage=dict(displays=len(clocks),diagnostic_displays=len(work),timed=len(dt),
                              omitted_terminal=len(work)-len(dt)),
                motion=dict(window_ms=250,accepted_ms=[150,350],minimum_common_projectors=3,
                            fast_two_or_more_ranges_m_s=FAST,quiet_all_common_ranges_m_s=LOW,
                            sensitivity=sensitivity),
                cadence={mode:{(category or 'all'):group(read,category)
                               for category in (None,'fast','quiet','intermediate','unknown')}
                         for mode,read in [('original_reads',True),('without_reads',False)]},
                scheduler=dict(allowance_ms=TIME_CAP_MS,tile_cap=TILE_CAP,
                               reached_tile_cap=sum(w.ran>=TILE_CAP for w in work.values()),
                               elapsed_at_least_cap=scheduling(exhausted),
                               with_dynamic_skips=scheduling([w for w in exhausted if w.denied]),
                               without_dynamic_skips=scheduling([w for w in exhausted if not w.denied])),
                limits=['Chest-to-projector range changes proxy motion. Lamp motion, animation and geometry can affect them. Quiet does not prove a stationary avatar.',
                        'Eye speed uses consecutive camera positions. Exact held view requires identical matrices, origin and surface size.',
                        'Intervals run from one main cull start to the next. Both groups include private caster replays. Neither is clean viewer timing.',
                        'Own elapsed includes CPU and driver waits. The recorded dynamic skip count excludes static work left pending. Stale candidates are not measured lighting errors.'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('session',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    output = EVIDENCE/'motion-cost.json'
    result = (json.dumps(analyse(args.session),indent=2,allow_nan=False)+'\n').encode()
    if args.record:
        output.write_bytes(result)
    check(result==output.read_bytes(),'Unexpected motion summary')
    print('PASS. Verified session inputs, per-display work, motion groups and scheduler totals.')
