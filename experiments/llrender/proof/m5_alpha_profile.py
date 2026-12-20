# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare stochastic GPU stages using complete frame windows from one Tracy visit.

Use FTM_FRAME.csv from tracy-csvexport -u -f FTM_FRAME and gpu.tsv from
tracy_gpu.cpp alongside world.tracy. Supply M5.csv from -u -f "M5 " for
an M5 visit. Only the pinned resident trace may refresh the baseline.
Use --stalls for the M5 frame timing report. Also supply summary.csv from
tracy-csvexport and df-Display.csv from -u -f "df Display".
"""
import argparse
from collections import Counter, defaultdict
import csv
import json
from pathlib import Path

from demand_profile import containing, digest, EVIDENCE, nonoverlap, stats
from replay import require

BASELINE = EVIDENCE/'m5-alpha-baseline.json'
STALL_TRACE = EVIDENCE/'m5-stalls-trace.json'
STALL_SHA = 'ca557a70596b34141e2d58b416b420d3b9857d53bbcbab765a92ca1d036c3036'
TAG = 'alpha stochastic '
OUTER = ('begin', 'total alpha', 'depth', 'accumulation', 'composite')
CHILDREN = {'begin': ('depth spread',), 'composite': ('temporal resolve',),
            'temporal resolve': ('measure', 'blend')}
SCOPES = OUTER + tuple(child for children in CHILDREN.values() for child in children)
MARKER = 'M5 stochastic measure'
PRESENT, ARENA = 'M5 present', 'M5 static arena'


def cpu(path, name):
    with path.open(encoding='utf-8-sig', newline='') as f:
        rows = [(int(r['ns_since_start']), int(r['exec_time_ns']), r['thread'])
                for r in csv.DictReader(f) if r['name'] == name]
    require(rows and len({t for _, _, t in rows}) == 1, 'missing or multi-threaded '+name)
    windows = sorted((a, a+b) for a, b, _ in rows)
    require(all(a <= b for a, b in windows) and nonoverlap(windows), 'overlap in '+name)
    return rows[0][2], windows


def enclosed(outer, inner):
    a, b, x, y = outer
    return a <= inner[0] <= inner[1] <= b and x <= inner[2] <= inner[3] <= y


def split(z):
    for parent, kids in CHILDREN.items():
        require(all(enclosed(z[parent], z[k]) for k in kids), 'wrong parent '+parent)
    for keys in (OUTER, CHILDREN['temporal resolve']):
        require(nonoverlap([z[k][:2] for k in keys]) and nonoverlap([z[k][2:] for k in keys]),
                'overlapping or reordered stochastic work')
    elapsed = {key: y-x for key, (_, _, x, y) in z.items()}
    elapsed['outer sum'] = sum(elapsed[k] for k in OUTER)
    for parent, kids in CHILDREN.items():
        elapsed[parent+' outside children'] = elapsed[parent] - sum(elapsed[k] for k in kids)
    return elapsed


def stall_report(folder, main, frames, by_frame, alpha):
    """Keep only fixed zone labels and timings. Never copy source paths or free text."""
    import numpy as np

    def timing(values):
        p50, p95, p99 = np.percentile(values, [50, 95, 99])/1e6
        return dict(n=len(values), mean=round(sum(values)/len(values)/1e6, 6),
                    p50=round(float(p50), 6), p95=round(float(p95), 6),
                    p99=round(float(p99), 6), peak=max(values)/1e6)

    require(alpha['m5'] and len(frames) > 1, 'M5 visit required')
    with (folder/'summary.csv').open(encoding='utf-8-sig', newline='') as f:
        summary = {r['name']: (int(r['counts']), int(r['max_ns'])) for r in csv.DictReader(f)
                   if r['name'].startswith('M5 ') or r['name'] in ('FTM_FRAME', 'df Display')}
    windows = {}
    for label in ('FTM_FRAME', 'df Display', 'M5 acquire', 'M5 extract world', MARKER,
                  'M5 publish world', PRESENT, ARENA):
        source = {'FTM_FRAME': 'FTM_FRAME.csv', 'df Display': 'df-Display.csv'}.get(label, 'M5.csv')
        thread, spans = cpu(folder/source, label)
        require(thread == main and summary.get(label) == (len(spans), max(b-a for a, b in spans)),
                'summary count or peak mismatch for '+label)
        rows = windows[label] = {}
        for a, b in spans:
            i = containing(frames, a, b)
            if i is not None:
                require(i not in rows, 'duplicate CPU scope '+label)
                rows[i] = (a, b)
        require(rows and (label == ARENA or len(rows) == len(frames)), 'incomplete CPU scope '+label)
    require(set(summary) == set(windows), 'unexpected M5 CPU scope')
    zones = ('M5 acquire', 'M5 extract world', MARKER, 'M5 publish world', PRESENT)
    for i, (start, end) in windows['df Display'].items():
        work = [windows[k][i] for k in zones]
        require(start <= work[0][0] and work[-1][1] <= end and nonoverlap(work), 'M5 CPU order')
        if i in windows[ARENA]:
            a, b = windows[ARENA][i]
            require(work[-1][0] <= a <= b <= work[-1][1], 'CPU arena outside present')
    cpu_ms = {k: timing([b-a for a, b in r.values()]) for k, r in windows.items()}
    charge = [sum(windows[k][i][1]-windows[k][i][0] for k in zones) for i in range(len(frames))]
    cpu_ms['M5 outer sum'] = timing(charge)
    durations = [b-a for a, b in frames]
    intervals = [c-a for (a, _), (c, _) in zip(frames, frames[1:])]
    gaps = [c-b for (_, b), (c, _) in zip(frames, frames[1:])]
    measure_peak = max(windows[MARKER], key=lambda i: windows[MARKER][i][1]-windows[MARKER][i][0])
    paired_ms = None
    samples = defaultdict(list)
    for i, groups in enumerate(by_frame):
        if not groups:
            continue
        require(all(len(groups[k]) == 1 for k in (*SCOPES, 'Frame', PRESENT))
                and len(groups[ARENA]) <= 1, 'partial GPU scopes')
        z = {k: v[0] for k, v in groups.items() if v}
        require(all(enclosed(z['Frame'], v) for v in z.values()), 'GPU scope outside frame')
        require(z['composite'][3] <= z[PRESENT][2], 'GPU composite overlaps presentation')
        if ARENA in z:
            require(i in windows[ARENA] and enclosed(z[PRESENT], z[ARENA]), 'GPU arena outside present')
        for k, (_, _, a, b) in z.items():
            samples[k].append(b-a)
        if i == measure_peak:
            paired_ms = samples['measure'][-1]/1e6
        samples['M5 outer sum'].append(samples['measure'][-1]+samples[PRESENT][-1])
        samples['outer sum'].append(sum(z[k][3]-z[k][2] for k in OUTER))
    require(len(samples['Frame']) == alpha['measured'], 'GPU frame count mismatch')
    return dict(spdx=alpha['spdx'], trace_sha256=alpha['trace_sha256'],
                frame_span_ms=(frames[-1][1]-frames[0][0])/1e6,
                cpu_frames_ge_100ms=sum(v >= 100_000_000 for v in durations),
                cpu_frames_ge_1s=sum(v >= 1_000_000_000 for v in durations),
                intervals_ge_1s=sum(v >= 1_000_000_000 for v in intervals),
                max_start_interval_ms=max(intervals)/1e6, max_end_to_next_start_ms=max(gaps)/1e6,
                m5_in_slowest_cpu_frame_ms=charge[durations.index(max(durations))]/1e6,
                gpu_measure_at_cpu_measure_peak_ms=paired_ms,
                cpu_ms=cpu_ms, excluded_gpu_frames=alpha['excluded'],
                gpu_ms={k: timing(samples[k]) for k in
                        ('Frame', PRESENT, ARENA, 'M5 outer sum', *OUTER, 'measure', 'outer sum')},
                scope=['Complete FTM_FRAME windows only. CPU zones include waits. Peaks can occur on different frames.',
                       'Present includes static arena and excludes platform swap. M5 sums count arena once.',
                       'GPU M5 sum is measure plus present. Stochastic outer sum includes measure inside composite.'])


def profile(folder, stalls=False):
    main, frames = cpu(folder/'FTM_FRAME.csv', 'FTM_FRAME')
    by_frame = [defaultdict(list) for _ in frames]
    labels = {(TAG+k).encode(): k for k in SCOPES}
    if stalls:
        labels.update({k.encode(): k for k in ('Frame', PRESENT, ARENA)})
    m5 = False
    with (folder/'gpu.tsv').open('rb') as f:
        require(next(f).decode('utf-8-sig').split() ==
                'name line cpu_start cpu_end gpu_start gpu_end'.split(), 'GPU schema')
        for line in f:
            name, _, data = line.partition(b'\t')
            if name == b'M5 present':
                m5 = True
            if name not in labels:
                continue
            _, a, b, x, y = map(int, data.split())
            require(a <= b and x <= y, 'reversed zone')
            i = containing(frames, a, b)
            if i is not None:
                by_frame[i][labels[name]].append((a, b, x, y))
    marks = defaultdict(list)
    if m5:
        thread, spans = cpu(folder/'M5.csv', MARKER)
        require(thread == main, 'wrong measurement thread')
        for a, b in spans:
            marks[containing(frames, a, b)].append((a, b))
    accepted, omitted = [], Counter()
    for i, groups in enumerate(by_frame):
        if not groups:
            omitted['no_stochastic_stages'] += 1
            continue
        if any(len(groups[key]) != 1 for key in SCOPES):
            omitted['partial_or_multiple_stages'] += 1
            continue
        z = {k: groups[k][0] for k in SCOPES}
        if m5:
            a, b = z['measure'][:2]
            require(len(marks[i]) == 1 and a <= marks[i][0][0] <= marks[i][0][1] <= b,
                    'M5 marker outside measurement')
        accepted.append(split(z))
    require(accepted, 'no complete temporal frames')
    result = dict(spdx='GPL-3.0-or-later', trace_sha256=digest(folder/'world.tracy'), m5=m5,
                complete_cpu_frames=len(frames), measured=len(accepted), excluded=omitted,
                gpu_ms={k: stats([row[k] for row in accepted]) for k in accepted[0]},
                scope=['One complete ordered set of stochastic scopes within each CPU frame.',
                       'Outer sum includes begin, total alpha, depth, accumulation and composite once.',
                       'Nested rows overlap their parent. Timings exclude gaps between outer scopes.'])
    return stall_report(folder, main, frames, by_frame, result) if stalls else result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path)
    parser.add_argument('--stalls', action='store_true')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--record', action='store_true')
    mode.add_argument('--verify', action='store_true')
    args = parser.parse_args()
    result = profile(args.folder, args.stalls)
    if args.stalls and (args.record or args.verify):
        require(result['trace_sha256'] == STALL_SHA, 'wrong M5 visit')
        if args.record:
            STALL_TRACE.write_text(json.dumps(result, indent=2, allow_nan=False)+'\n', encoding='utf-8', newline='\n')
        require(result == json.loads(STALL_TRACE.read_bytes()), 'M5 trace changed')
        print('PASS M5 CPU frame ms', result['cpu_ms']['FTM_FRAME'])
    elif args.record or args.verify:
        ref = json.loads((EVIDENCE/'resident-profile.json').read_bytes())['trace']
        require(not result['m5'] and result['trace_sha256'] == ref['trace_sha256'] and
                result['complete_cpu_frames'] == ref['ftm']['frames'] and
                result['excluded'] == {'no_stochastic_stages': 1} and
                result['measured']+1 == ref['ftm']['frames'], 'wrong resident control')
        if args.record:
            BASELINE.write_text(json.dumps(result, indent=2, allow_nan=False)+'\n', encoding='utf-8', newline='\n')
        require(result == json.loads(BASELINE.read_bytes()), 'baseline changed')
        print('PASS', result['measured'], 'frames, mean GPU ms',
              {k:v['mean'] for k,v in result['gpu_ms'].items()})
    else:
        print(json.dumps(result, indent=2, allow_nan=False))
