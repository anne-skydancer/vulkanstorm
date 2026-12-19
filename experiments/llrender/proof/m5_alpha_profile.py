# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare stochastic GPU stages using complete frame windows from one Tracy visit.

Use FTM_FRAME.csv from tracy-csvexport -u -f FTM_FRAME and gpu.tsv from
tracy_gpu.cpp alongside world.tracy. Supply M5.csv from -u -f "M5 " for
an M5 visit. Only the pinned resident trace may refresh the baseline.
"""
import argparse
from collections import Counter, defaultdict
import csv
import json
from pathlib import Path

from demand_profile import containing, digest, EVIDENCE, nonoverlap, stats
from replay import require

BASELINE = EVIDENCE/'m5-alpha-baseline.json'
TAG = 'alpha stochastic '
OUTER = ('begin', 'total alpha', 'depth', 'accumulation', 'composite')
CHILDREN = {'begin': ('depth spread',), 'composite': ('temporal resolve',),
            'temporal resolve': ('measure', 'blend')}
SCOPES = OUTER + tuple(child for children in CHILDREN.values() for child in children)
MARKER = 'M5 stochastic measure'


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


def profile(folder):
    main, frames = cpu(folder/'FTM_FRAME.csv', 'FTM_FRAME')
    by_frame = [defaultdict(list) for _ in frames]
    labels = {(TAG+k).encode(): k for k in SCOPES}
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
    return dict(spdx='GPL-3.0-or-later', trace_sha256=digest(folder/'world.tracy'), m5=m5,
                complete_cpu_frames=len(frames), measured=len(accepted), excluded=omitted,
                gpu_ms={k: stats([row[k] for row in accepted]) for k in accepted[0]},
                scope=['One complete ordered set of stochastic scopes within each CPU frame.',
                       'Outer sum includes begin, total alpha, depth, accumulation and composite once.',
                       'Nested rows overlap their parent. Timings exclude gaps between outer scopes.'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--record', action='store_true')
    mode.add_argument('--verify', action='store_true')
    args = parser.parse_args()
    result = profile(args.folder)
    if args.record or args.verify:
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
