# SPDX-License-Identifier: GPL-3.0-or-later
"""Audit anonymous static motion, caster reuse and shadow coverage counters in one viewer log."""
import argparse
from collections import Counter
import json
from pathlib import Path

import reuse_walk as rw
import shadow_work as sw
from replay import require

STARTUP = 'Fixed shadow motion validation enabled'
TAG = 'StaticMotionV1 '
FIELDS = 'frames examined paired valid unchanged stationary uniqueHits sharedHits'.split()
ORDER = (rw.WIDE, sw.TAG, TAG, rw.REUSE, rw.PAGES)


def decode(line):
    parts = line.split(TAG, 1)[-1].split()
    require(TAG in line and len(parts) == len(FIELDS), 'invalid StaticMotionV1 record')
    row = {}
    for key, part in zip(FIELDS, parts):
        name, _, value = part.partition('=')
        require(name == key and value.isascii() and value.isdecimal() and len(value) <= 20
                and int(value) < 2**64, 'invalid StaticMotionV1 field')
        row[key] = int(value)
    require(row['frames'] == 64, 'misaligned motion update count')
    require(row['examined'] >= row['paired'] >= row['valid'] >= row['unchanged'] >= row['stationary'],
            'inconsistent motion decision counts')
    # One discarded box can touch many tiles. Multiple boxes touching the
    # same tile produce one hit per update in ChangeIndex::apply.
    require(row['stationary'] or not (row['uniqueHits'] or row['sharedHits']),
            'motion hits without discarded boxes')
    return row


def summarize(lines):
    rows = []
    startup = truncated = False

    def audit():
        nonlocal startup, truncated
        index = 0
        source = iter(lines)
        for line in source:
            startup |= STARTUP in line
            tag = next((t for t in ORDER if t in line), None)
            if tag is None or (not index and tag == sw.TAG):
                # reuse_walk checks standalone release tails and shutdown.
                yield line
                continue
            require(tag == ORDER[index], 'missing, repeated or reordered motion block record')
            index = (index+1) % len(ORDER)
            if tag != TAG:
                yield line
                continue
            body = line.split(TAG, 1)[1]
            if not line.endswith('\n') and (body.rstrip().endswith('=') or body.count('=') < len(FIELDS)):
                require(next(source, None) is None, 'incomplete motion record before end of log')
                truncated = True
                break
            rows.append(decode(line))

    # Keep one authority for all existing shadow work and reuse checks.
    report = rw.summarize(audit())
    blocks = report['blocks']
    discarded = len(rows) + int(truncated) - blocks
    require(discarded in (0, 1) and (not discarded or report['discarded_final_records'] >= 2),
            'motion and reuse block counts disagree')
    report['discarded_final_records'] += discarded
    totals = Counter()
    for row in rows[:blocks]:
        totals.update(row)
    require(totals['frames'] == report['all_shadow_work']['frames'] == report['rigged_ranges']['frames'],
            'motion and reuse totals disagree')
    report['static_motion'] = dict(
        totals, startup_seen=startup, blocks_with_stationary=sum(r['stationary'] > 0 for r in rows[:blocks]),
        retained_candidates=dict(
            unpaired_or_uncertain=totals['examined']-totals['paired'],
            invalid_snapshot=totals['paired']-totals['valid'],
            new_or_changed_state=totals['valid']-totals['unchanged'],
            extent_or_event_mismatch=totals['unchanged']-totals['stationary']),
        stationary_pct_of_examined=(round(100*totals['stationary']/totals['examined'], 4)
                                    if totals['examined'] else None))
    report['limits'].extend([
        'Motion counts candidate roots per update. A passing log can have no stationary candidates.',
        'uniqueHits counts potential tile invalidations avoided. sharedHits counts tiles also hit by real events. '
        'Neither count measures saved draws or GPU time.',
        'Motion accumulates before the no-work early return. The 64 metered updates delimit publication, '
        'and additional unmetered visits can contribute motion counts.'])
    return report


def test():
    motion = TAG+'frames=64 examined=12 paired=10 valid=8 unchanged=5 stationary=1 uniqueHits=31 sharedHits=2'
    zero = TAG+'frames=64 examined=0 paired=0 valid=0 unchanged=0 stationary=0 uniqueHits=0 sharedHits=0'
    rows = [rw.WIDE+'active=2 deferred=1 partial=1 repairs=2 incomplete=0 cpuMs=0.25',
            sw.TAG+'frames=64 boxes=1 global=0 hits=2 repeats=0 failed=0 timed=60 missed=4 '
            'active=2 retained=2 promoted=0 under=0 extra=0 stale=0 fallback=0 calls=0,0,0,0,5 '
            'fixed=0,0,0 poses=3,1,1 base=0,0,0 causes=0,0,0,0,0,0,0,0,0 sources=0,0,0,0,0,0,0,0,0,0 '
            'cpuMs=0,0,0,0,3 gpuNs=0,0,0,0,60000000',
            motion,
            rw.REUSE+'frames=64 draws=6 inputTriangles=3200 skippedTriangles=1280 omittedDraws=1 '
            'spans=7 fallbackDraws=2 builds=1 poses=2 hits=2 deferred=1',
            rw.PAGES+'frames=64 bulbs=2 incomplete=0 requested=14 dense=1 missing=0 avatars=4 peakSlabs=3']
    tail = rows[1].replace('frames=64', 'frames=4').replace('timed=60', 'timed=0').replace('60000000', '0')
    source = ['Avatar shadow reuse enabled', STARTUP] + rows*2 + [tail, 'Goodbye!']
    report = summarize('log prefix '+line+'\n' for line in source)
    result = report.pop('static_motion')
    require(report['passed'] and result['startup_seen'] and result['frames'] == 128
            and result['blocks_with_stationary'] == 2 and result['uniqueHits'] == 62 and result['sharedHits'] == 4
            and result['stationary_pct_of_examined'] == 8.3333
            and list(result['retained_candidates'].values()) == [4, 4, 6, 8], 'motion totals')
    original = rw.summarize(source)
    report['limits'] = report['limits'][:len(original['limits'])]
    require(report == original, 'reuse accounting changed')
    require(summarize(rows[:2]+[zero]+rows[3:])['static_motion']['stationary_pct_of_examined'] is None,
            'empty motion counters')
    for part in (rows[:1], rows[:2], rows[:3], rows[:4], rows[:2]+[TAG+'frames=64 examined=']):
        log = summarize(rows+part)
        require(log['discarded_final_records'] == len(part) and log['static_motion']['frames'] == 64,
                'truncated final block')
    require(not summarize(rows+rows[:3]+['Goodbye!'])['passed'], 'missing final reuse on clean exit')
    require(not summarize(rows[:-1]+[rows[-1].replace('missing=0', 'missing=1')])['passed'], 'lost coverage failure')
    malformed = [rows[:2]+rows[3:], rows[:3]+rows[2:], rows[:1]+[motion, rows[1]]+rows[3:],
                 rows[:2]+[TAG+'frames=64 examined=']+rows[3:]]
    for old, new in [('=64', '=63'), ('examined=12', 'examined=9'), ('valid=8', 'valid=11'),
                     ('unchanged=5', 'unchanged=9'), ('stationary=1', 'stationary=6'),
                     ('stationary=1', 'stationary=0'), ('sharedHits=2', 'sharedHits=-1'),
                     ('sharedHits=2', 'sharedHits='+str(2**64)), ('sharedHits=2', 'uniqueHits=2'),
                     ('sharedHits=2', 'sharedHits=2 extra=0'), ('sharedHits=2', 'sharedHits=bad')]:
        malformed.append(rows[:2]+[motion.replace(old, new)]+rows[3:])
    for bad in malformed:
        try:
            summarize(rows+bad)
        except ValueError:
            continue
        raise AssertionError('invalid motion block accepted')
    print('Motion accounting, inherited reuse checks, truncation and malformed records passed')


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
        except OSError:
            parser.error('unable to read viewer log')
        except ValueError as exc:
            parser.error(str(exc))
        print(json.dumps(report, indent=2, allow_nan=False))
        raise SystemExit(0 if report['passed'] else 1)
