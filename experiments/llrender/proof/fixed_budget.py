# SPDX-License-Identifier: GPL-3.0-or-later
"""Bound fixed shadow work beyond the selector and the first-fill burst in six direct traces."""
import argparse
from collections import Counter, defaultdict
import csv
import hashlib
import json
from pathlib import Path

from direct_cost import owner
from replay import require
from shadow_cost import summary

EVIDENCE = Path(__file__).resolve().parents[1]/'evidence'
TARGET = EVIDENCE/'fixed-budget.json'
# Recorded quality build, GL 4.6 direct policy, no comparison redraws.
# LLProjectorShadows::update skips needs_layer under this policy. No own
# keys enter selectFrame. The ordinary dynamic and static lists therefore
# spend one shared predicted budget. A single over-cap progress pick must
# run alone. Even with kEps=0.0001 ms, 21 * 0.05 ms exceeds 1 ms.
CAP_NS = 1_000_000
PICKS = CAP_NS//50_000
BURST = 8
CANDIDATE_FACES = 16*6


def intervals(path, label):
    with path.open(encoding='ascii', newline='') as f:
        rows = list(csv.DictReader(f))
    require(rows and all(r['name'] == label and r['thread'] == '1' for r in rows),
            f'unexpected thread or zone in {path.name}')
    windows = sorted((int(r['ns_since_start']), int(r['ns_since_start'])+int(r['exec_time_ns']))
                     for r in rows)
    require(all(a < b for a,b in windows) and all(b <= c for (_,b),(c,_) in zip(windows,windows[1:])),
            f'bad {label} nesting')
    return windows


def segment(folder, ref):
    # Same CPU nesting and submission-to-GPU join as direct_cost.report.
    # Keep submission order inside each fixed list to bound exact suffixes.
    displays = intervals(folder/'display.csv', 'df Display')
    poses = intervals(folder/'pose.csv', 'current pose shadow groups')
    passes = intervals(folder/'shadow.csv', 'LLPipeline::renderShadow')
    local = intervals(folder/'body.csv', 'separate body shadow casters')
    tags = Counter(owner(passes,a,b) for a,b in local)
    require(None not in tags and max(tags.values()) == 1, 'unpaired local pass markers')
    gpu, frames = defaultdict(list), []
    with (folder/'gpu.tsv').open(encoding='utf-8', newline='') as f:
        for r in csv.DictReader(f, delimiter='\t'):
            a,b,s,e = (int(r[k]) for k in ('cpu_start','cpu_end','gpu_start','gpu_end'))
            if r['name'] == 'Frame':
                frames.append((a,b,s,e))
            elif r['name'] == 'renderShadow':
                gpu[owner(passes,a,b)].append((s,e))
    per_display = defaultdict(list)
    for j,(a,b) in enumerate(passes):
        i = owner(displays,a,b)
        if i is not None:
            per_display[i].append((j,a,b))
    result, totals = [], Counter()
    costs = defaultdict(list)
    for i,(l,r) in enumerate(displays):
        frame = [(s,e) for a,b,s,e in frames if a <= l < r <= b and s < e]
        pose = [(a,b) for a,b in poses if l <= a < b <= r]
        batch = per_display[i]
        if len(frame) != 1 or len(pose) != 1 or not batch:
            continue
        (start,end), = frame
        (opened,closed), = pose
        last, fixed, counters = start, [], Counter()
        for j,a,b in batch:
            require(len(gpu[j]) == 1, 'missing or duplicated GPU pass')
            s,e = gpu[j][0]
            require(last <= s <= e <= end, 'GPU overlap or range error')
            last = e
            if opened <= a <= b <= closed:
                require(j in tags, 'unidentified dynamic pass')
                kind = 'dynamic'
            elif j in tags:
                require(b <= opened, 'fixed draw outside the producer prefix')
                fixed.append((b-a, e-s))
                kind = 'fixed'
            else:
                kind = 'other'
            counters[kind] += 1
            counters[kind+'_gpu'] += e-s
            counters[kind+'_cpu'] += b-a
        for kind in ('fixed','dynamic','other'):
            totals[kind] += counters[kind]
            for clock in ('cpu','gpu'):
                costs[kind,clock].append(counters[kind+'_'+clock])
        result.append((end-start, fixed, counters['dynamic']))
    require(len(displays) == ref['displays'] and len(result) == ref['matched'] and
            ref['excluded'] == {'frame_or_group':len(displays)-len(result)}, 'different frame acceptance')
    require(summary([t for t,_,_ in result]) == ref['frame_gpu_ms'], 'different GPU frames')
    require(all(totals[k] == ref['passes'][k]['total'] for k in totals) and
            all(summary(ns) == ref[clock+'_ms'][kind] for (kind,clock),ns in costs.items()),
            'different CPU or GPU pass accounting')
    return result


def timed_picks(fixed):
    # Conditional sensitivity only. Clock conversion and any discrepancy
    # between Tracy and LLTimer are absent from the capture. Discount 10%
    # plus 10 us per measured CPU span. Count the crossing item in full.
    spent = picks = 0
    for cpu,_ in fixed[:PICKS]:
        if spent >= CAP_NS:
            break
        spent += max(0, cpu*9//10-10_000)
        picks += 1
    return picks


def tail(fixed, mode):
    if mode == 'fixed':
        return fixed
    prefix = timed_picks(fixed) if mode == 'timing_sensitivity' else PICKS
    mandatory = fixed[prefix+BURST:]
    if mode == 'beyond_candidate_repairs':
        # Candidate point repairs are a subset of the mandatory prefix.
        # Retained lights can interleave them. Removing the 96 most costly
        # GPU spans anywhere in the suffix allows every such interleaving.
        return sorted(mandatory, key=lambda span:span[1], reverse=True)[CANDIDATE_FACES:]
    if mode == 'overlay_if_at_most_16_point_lamps':
        # Point repairs precede overlay-base refreshes. This stronger bound
        # needs an external cap on the entire point population, held included.
        return mandatory[CANDIDATE_FACES:]
    require(mode in ('mandatory','timing_sensitivity'), 'unknown bound')
    return mandatory


def coverage(rows):
    # ChangeIndex::apply(everything) marks every eligible, previously clean
    # tile pending. Every placed, volume-valid face requested for a pose
    # must then be filled or refreshed in this update. Each renderTile emits
    # one fixed call. execute visits each lamp once, with one renderLayer
    # per bit and at most one dynamic call per layer. Empty draws, invalid
    # groups, restoration and extra off-avatar fixed work can only add slack.
    # This tests the same update, never the history of older pending work.
    deficits = [d-len(f) for _,f,d in rows]
    compatible = [f for _,f,d in rows if len(f) >= d]
    return dict(dynamic_calls=sum(d for _,_,d in rows),
                without_dynamic_calls=sum(d == 0 for _,_,d in rows),
                fixed_fewer=sum(x > 0 for x in deficits),
                fixed_equal=sum(x == 0 for x in deficits),
                fixed_more=sum(x < 0 for x in deficits),
                max_blanket_displays=len(compatible),
                min_dynamic_calls_without_same_update_fixed=sum(max(x,0) for x in deficits),
                max_deficit=max(0,max(deficits)),
                fixed_calls_in_compatible_displays=sum(map(len,compatible)),
                fixed_gpu_ms_in_compatible_displays=round(sum(g for f in compatible for _,g in f)/1e6,4))


def aggregate(rows):
    result = dict(matched=len(rows), coverage=coverage(rows))
    total_frame = sum(t for t,_,_ in rows)
    total_fixed = sum(g for _,fixed,_ in rows for _,g in fixed)
    for mode in ('fixed','mandatory','beyond_candidate_repairs',
                 'overlay_if_at_most_16_point_lamps','timing_sensitivity'):
        selected = [tail(fixed,mode) for _,fixed,_ in rows]
        gpu = [sum(g for _,g in batch) for batch in selected]
        calls = sum(map(len,selected))
        result[mode] = dict(calls=calls, mean_calls=round(calls/len(rows),4),
                            minimum_calls=min(map(len,selected)), gpu_ms=summary(gpu),
                            gpu_pct_fixed=round(100*sum(gpu)/total_fixed,4),
                            gpu_pct_frame=round(100*sum(gpu)/total_frame,4),
                            displays_over_40ms_gpu=sum(t > 40_000_000 for t in gpu))
    return result


def measure(folder):
    ref = json.loads((EVIDENCE/'quality-walks.json').read_bytes())
    pin = json.loads((EVIDENCE/'quality-policy.json').read_bytes())
    require(pin['binary_sha256'] == ref['binary_sha256'], 'wrong direct launch')
    routes, hashes, combined = {}, {}, []
    for capture in ref['captures']:
        label = capture['label']
        rows = []
        for n,entry in enumerate(capture['segments'],1):
            name = f'{label}-{n}'
            with (folder/(name+'.tracy')).open('rb') as f:
                digest = hashlib.file_digest(f,'sha256').hexdigest()
            require(digest == entry['trace_sha256'], 'wrong trace')
            hashes[name] = digest
            rows.extend(segment(folder/(name+'-zones'),entry))
        routes[label] = aggregate(rows)
        require(routes[label]['matched'] == capture['matched'] and
                routes[label]['coverage']['dynamic_calls'] == capture['dynamic_calls'] and
                routes[label]['fixed']['calls'] == capture['fixed_calls'], 'route drift')
        combined.extend(rows)
    require(len(hashes) == 6 and len(combined) == 471, 'incomplete walk set')
    return dict(spdx='GPL-3.0-or-later', binary_sha256=ref['binary_sha256'], trace_sha256=hashes,
                prefix_limits=dict(predicted_picks=PICKS, additional_first_fills=BURST,
                                   nearby_point_candidate_faces=CANDIDATE_FACES),
                routes=routes, combined=aggregate(combined),
                interpretation=[
                    'Direct GL 4.6 with current-pose grouping and recording disabled. One update per matched display. All fixed calls precede the pose group. All pass counts and CPU and GPU distributions match quality-walks.json.',
                    'If everything is applied in an update, all previously clean, drawn, placed, volume-valid faces become pending. Previously pending faces still need refresh and undrawn faces need fills. Every face drawn by the pose group must then have its own fixed call first. Fixed count at least dynamic count is necessary, never sufficient.',
                    'This inference requires complete markers, stable lamp readability and valid tile volumes through submission. A failed renderTile returning before renderShadow followed by acceptance of an old pending base would break the implication. The recorded readiness test does not itself reject pending. These traces lack per-face success flags.',
                    'Coverage bounds apply only to blanket invalidation applied in the same display. Earlier pending changes, local boxes reaching many tiles, silent failures and the exact causes of fixed calls are unresolved. Compatible displays may have no blanket event at all.',
                    'The selector spends at least 0.05 ms of predicted cost per ordinary item across both lists. No own exemption applies. One over-budget progress pick runs alone. At most 20 picks, plus at most eight additional new tiles, precede the mandatory loops. Dropping this entire prefix needs no Tracy-to-ledger clock agreement.',
                    'Mandatory counts and GPU times are lower bounds on point repairs plus fixed redraws required before current poses. Cause, lamp, receiver and visibility are absent. A fixed pass can include changed objects. Measured spans include profiling overhead and any stalls.',
                    'Beyond candidate repairs also removes the 96 costliest remaining GPU spans per display, allowing six repairs on each of 16 nearby point candidates. The remainder is overlay-base work or point repairs on retained records outside that candidate list.',
                    'The held-record loop can retain additional points when fewer than 16 candidates are present. Only if total point lamps stay within 16 can the ordered suffix after 96 further calls be attributed to overlay-base redraws alone. This is a scenario, not an observed cap.',
                    'Timing sensitivity assumes each ledger charge covers at least 90% of its nested CPU span minus 10 microseconds. The full crossing call and eight first fills remain excluded. Tracy does not record ledger time, so use mandatory for clock-independent bounds.',
                    'Rows overlap. Percentages use summed GPU times. The 40 ms comparison uses a 25 FPS frame interval, without inferring unprofiled performance or savings.'
                ])


def checks():
    require(PICKS == 20 and BURST == 8 and CANDIDATE_FACES == 96, 'recorded policy')
    cases = [(300_000,1)]*28+[(300_000,2)]*96+[(300_000,100)]
    require(len(tail(cases,'mandatory')) == 97 and timed_picks(cases) == 4, 'prefix or overshoot')
    require(timed_picks([(2_000_000,0)]*2) == 1 and timed_picks([(1_000,0)]*99) == 20,
            'progress or predicted cap')
    require(tail(cases,'beyond_candidate_repairs') == [(300_000,2)] and
            tail(cases,'overlay_if_at_most_16_point_lamps') == [(300_000,100)], 'held point interleaving')
    require(not tail(cases[:28],'mandatory'), 'small batch')
    # A surplus of unrelated fixed calls on another display cannot offset
    # missing same-display bases. Equal counts cannot prove a blanket hit.
    distinct = coverage([(100,cases[:3],5),(100,cases[:7],2),(100,cases[:1],1)])
    require(distinct['fixed_fewer'] == distinct['fixed_more'] == distinct['fixed_equal'] == 1 and
            distinct['max_blanket_displays'] == 2 and
            distinct['min_dynamic_calls_without_same_update_fixed'] == 2 and
            distinct['fixed_calls_in_compatible_displays'] == 8, 'blanket coverage bound')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    checks()
    result = measure(args.folder)
    if args.record:
        TARGET.write_text(json.dumps(result, indent=2, allow_nan=False)+'\n', encoding='utf-8', newline='\n')
    require(result == json.loads(TARGET.read_bytes()), 'fixed-budget evidence drift')
    for key,stats in {**result['routes'], 'combined':result['combined']}.items():
        print(key, stats['coverage'])
        for mode,measures in stats.items():
            if mode not in ('matched','coverage'):
                print(key, mode, measures['calls'], measures['gpu_ms']['mean'], measures['gpu_pct_fixed'])
