# SPDX-License-Identifier: GPL-3.0-or-later
"""Audit anonymous avatar shadow reuse counters in one direct viewer log."""
import argparse
from collections import Counter
import json
from pathlib import Path

import shadow_work as sw
import virtual_walk as vw
from replay import require

WIDE, REUSE, PAGES = 'WidePoseSampleV1 ', 'CasterReuseV1 ', 'VirtualCoverageV1 '
ORDER = (WIDE, sw.TAG, REUSE, PAGES)
FIELDS = {
    WIDE: 'active deferred partial repairs incomplete',
    REUSE: 'frames draws inputTriangles skippedTriangles omittedDraws spans fallbackDraws builds poses hits deferred',
    PAGES: 'frames bulbs incomplete requested dense missing avatars peakSlabs'}


def decode(tag, line):
    try:
        if tag == sw.TAG:
            return sw.decode(line)
        names = FIELDS[tag]
        body = line.split(tag, 1)[1]
        if tag == WIDE:
            body = body.split(' cpuMs=')[0]
        require(len(body.split()) == len(names.split()), 'field count')
        return vw.fields(tag+body, tag, names)
    except (ValueError, OverflowError):
        # Never echo unrelated log contents or a malformed field.
        raise ValueError('invalid '+tag.strip()+' record') from None


def validate(wide, work, r, c):
    require(r['frames'] == c['frames'] == work['frames'] == 64, 'misaligned update counts')
    require(c['incomplete'] <= c['bulbs'] and
            max(6*c['bulbs'], c['missing'], c['dense'], c['avatars']) <= c['requested'] and
            max(wide['partial'], wide['incomplete']) <= wide['active'], 'invalid coverage counts')
    # Pool::select always does one of pose, hit or fallback. A failed
    # build can fall back. One retained draw can split into several spans.
    draws, fallback = r['draws'], r['fallbackDraws']
    omitted, skipped = r['omittedDraws'], r['skippedTriangles']
    kept = r['inputTriangles'] - skipped
    extra_spans = r['spans'] - (draws-omitted)
    require(draws == r['poses'] + r['hits'] + fallback and
            r['deferred'] <= fallback and r['builds'] + r['deferred'] <= draws - r['hits'] and
            (r['poses'] or not r['hits']), 'inconsistent range decisions')
    # Every additional span needs a skipped gap. An empty fallback may
    # emit a span without a triangle, unlike a successfully selected range.
    require(omitted <= draws-fallback and 0 <= extra_spans <= skipped-omitted and
            r['spans'] <= kept+fallback and (not extra_spans or draws > omitted+fallback) and
            (draws or not r['inputTriangles']) and (draws > fallback or not skipped),
            'inconsistent triangle or emitted span counts')


def summarize(lines):
    pending, full, tails = [], [], []
    ranges, coverage, samples, checks = Counter(), Counter(), Counter(), Counter()
    peak = 0
    startup = goodbye = False
    lines = iter(lines)
    for line in lines:
        startup |= 'Avatar shadow reuse enabled' in line
        goodbye |= 'Goodbye!' in line
        tag = next((t for t in ORDER if t in line), None)
        if not tag:
            continue
        # A release before 64 updates emits only ShadowWork. In a log
        # copied mid-write the last physical line can also be incomplete.
        size = len(sw.SCALAR)+len(sw.FIELDS) if tag == sw.TAG else len(FIELDS[tag].split())
        if not line.endswith('\n') and (line.rstrip().endswith('=') or line.split(tag, 1)[1].count('=') < size):
            require(next(lines, None) is None, 'incomplete record before end of log')
            pending.append(None)
            break
        row = decode(tag, line)
        if tag == sw.TAG and row['frames'] < 64 and not pending:
            tails.append(line)
            continue
        # The four publications are ordered but can straddle a clock tick.
        require(tag == ORDER[len(pending)], 'missing, repeated or reordered block record')
        pending.append(row)
        if tag == sw.TAG:
            work_line = line
        if tag != PAGES:
            continue
        wide, work, r, c = pending
        validate(wide, work, r, c)
        checks['pose_face_shortfall'] += max(0, c['avatars']-work['calls.pose'])
        full.append(work_line)
        ranges.update(r)
        peak = max(peak, c.pop('peakSlabs'))
        coverage.update(c)
        samples.update(wide)
        pending.clear()

    require(full, 'no complete reuse and coverage blocks')
    work = sw.summarize(full)
    tail = sw.summarize(tails) if tails else None
    checks.update(incomplete_at_shutdown=int(goodbye and bool(pending)),
                  incomplete_cubes=coverage['incomplete'], missing_faces=coverage['missing'],
                  incomplete_wide_samples=samples['incomplete'], work_integrity=work['integrity_failures'],
                  partial_work_integrity=tail['integrity_failures'] if tail else 0,
                  no_rigged_input=int(not ranges['inputTriangles']),
                  no_range_evaluated=int(not ranges['poses']))
    ranges['submittedTriangles'] = ranges['inputTriangles']-ranges['skippedTriangles']
    ranges['skipped_pct'] = (round(100*ranges['skippedTriangles']/ranges['inputTriangles'], 4)
                             if ranges['inputTriangles'] else None)
    return dict(scope='All metered rigged ranges across all avatars in dynamic local lamp passes. '
                      'Repeated submissions count again. No per-avatar or pixel attribution.',
                blocks=len(full), startup_seen=startup, goodbye_seen=goodbye,
                discarded_final_records=len(pending), rigged_ranges=dict(ranges),
                requested_faces=dict(coverage, peakSlabs=peak),
                wide_last_update_samples=dict(samples), all_shadow_work=work,
                partial_shadow_work_only=tail, checks=dict(checks), passed=not any(checks.values()),
                limits=['The coverage avatars field counts requested faces holding avatars.',
                        'Fallback draws submit their full range. Multiple emitted spans can share one GL call.',
                        'GPU stage means cover timed updates only and include submission gaps. '
                        'They do not measure rigged ranges separately or prove a speedup.',
                        'Only complete 64-update blocks contribute reuse and coverage.'])


def test():
    rows = [WIDE+'active=2 deferred=1 partial=1 repairs=2 incomplete=0 cpuMs=0.25',
            sw.TAG+'frames=64 boxes=0 global=0 hits=0 repeats=0 failed=0 timed=60 missed=4 '
            'active=2 retained=2 promoted=0 under=0 extra=0 stale=0 fallback=0 calls=0,0,0,0,5 '
            'fixed=0,0,0 poses=3,1,1 base=0,0,0 causes=0,0,0,0,0,0,0,0,0 sources=0,0,0,0,0,0,0,0,0,0 '
            'cpuMs=0,0,0,0,3 gpuNs=0,0,0,0,60000000',
            REUSE+'frames=64 draws=6 inputTriangles=3200 skippedTriangles=1280 omittedDraws=1 '
            'spans=7 fallbackDraws=2 builds=1 poses=2 hits=2 deferred=1',
            PAGES+'frames=64 bulbs=2 incomplete=0 requested=14 dense=1 missing=0 avatars=4 peakSlabs=3']
    tail = rows[1].replace('frames=64', 'frames=4').replace('timed=60','timed=0').replace('60000000','0')
    report = summarize('log prefix '+row+'\n' for row in rows*2+[tail, 'Goodbye!'])
    require(report['passed'] and report['goodbye_seen'] and report['rigged_ranges']['submittedTriangles'] == 3840 and
            report['requested_faces']['peakSlabs'] == 3 and report['requested_faces']['avatars'] == 8 and
            report['all_shadow_work']['gpu_ms_per_timed_update']['pose'] == 1 and
            report['partial_shadow_work_only']['gpu_ms_per_timed_update']['pose'] is None, 'totals or tail')
    for part in (rows[:1], rows[:2], rows[:3], rows[:3]+[PAGES+'frames=64 bulbs=']):
        s = summarize(rows+part)
        require(s['blocks'] == 1 and s['discarded_final_records'] == len(part), 'truncated final block')
    for i, old, new in [(1,'stale=0','stale=1'), (3,'missing=0','missing=1'), (3,'avatars=4','avatars=6')]:
        require(not summarize(rows[:i]+[rows[i].replace(old,new)]+rows[i+1:])['passed'], 'missed failure')
    require(not summarize(rows+rows[:3]+['Goodbye!'])['passed'], 'missing final coverage on clean exit')
    for bad in (rows[:-1], rows[:3]+rows, rows+[WIDE+'active=2']+rows,
                rows[:2]+[rows[2].replace('hits=2','hits=3')]+rows[3:],
                rows[:2]+[rows[2].replace('=1280','=3201')]+rows[3:], rows[:3]+[rows[3].replace('=14','=11')]):
        try:
            summarize(bad)
        except ValueError:
            continue
        raise AssertionError('bad block accepted')
    print('Reuse accounting, coverage, partial release, truncation and failure checks passed')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__, epilog='Exit 1 for failed checks, 2 for invalid input.')
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('log', type=Path, nargs='?', help='local viewer log, prints aggregate JSON only')
    mode.add_argument('--test', action='store_true', help='exercise synthetic records without a viewer')
    args = parser.parse_args()
    if args.test:
        test()
    else:
        try:
            with args.log.open(encoding='utf-8', errors='replace') as source:
                report = summarize(source)
        except (ValueError, OSError) as exc:
            parser.error(str(exc))
        print(json.dumps(report, indent=2, allow_nan=False))
        raise SystemExit(0 if report['passed'] else 1)
