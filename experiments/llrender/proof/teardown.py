# SPDX-License-Identifier: GPL-3.0-or-later
"""Summarize recorded DisableSimulator handlers from one closed M5 viewer session."""
import argparse
import json
from pathlib import Path
import re

STEPS = 'dispatch unlink notify water scan stale mark neighbors walk compact land poll partitions cache release circuit'.split()
FIELDS = ('id display ordinal omitted removed map stale residual objects dead remaining '
          'start_ns wall_ns nested_ns frame_ns network_ns').split() + [s+'_ns' for s in STEPS]
MARKER = b'M5 DisableSimulator '


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def frame(rows):
    first = rows[0]
    omitted = first['omitted']  # repeated on every row in the same frame
    span = first['frame_ns']
    check(len(rows) <= 8 and (not omitted or len(rows) == 8), 'partial handler batch')
    check(first['network_ns'] <= span, 'invalid network time')
    children = [0]*len(rows)
    stack = []
    times = {step: 0 for step in STEPS}
    previous = 0
    for i, row in enumerate(rows):
        check(row['ordinal'] == i and row['removed'] <= 1 and
              all(row[k] == first[k] for k in ('display','omitted','frame_ns','network_ns')),
              'missing, duplicate or inconsistent handler')
        start, wall = row['start_ns'], row['wall_ns']
        check(previous <= start <= start+wall <= span, 'invalid handler interval')
        previous = start
        # Rows are in dispatch order. A nested handler's full time is
        # already in its parent's wall time. Sum only the exclusive steps.
        while stack and stack[-1][1] <= start:
            stack.pop()
        if stack:
            parent, end = stack[-1]
            check(start+wall <= end, 'crossing handler intervals')
            children[parent] += wall
        stack.append((i,start+wall))
        check(sum(row[s+'_ns'] for s in STEPS)+row['nested_ns'] == wall, 'handler steps do not reconcile')
        for s in STEPS:
            times[s] += row[s+'_ns']
    for child_ns, row in zip(children, rows):
        check(child_ns == row['nested_ns'] or (omitted and child_ns < row['nested_ns']),
              'nested time does not reconcile')
    step = max(times,key=times.get)
    return dict(id=first['id'], display=first['display'], handlers=len(rows),
                removed=sum(r['removed'] for r in rows), omitted=omitted, partial=bool(omitted),
                frame_ms=span/1e6, network_ms=first['network_ns']/1e6,
                recorded_handler_ms=sum(times.values())/1e6,
                dominant_step=step if times[step] else None, dominant_ms=times[step]/1e6)


def analyze(log):
    opened, closed = b'M5 device ready ', b'M5 device closed '
    check(log.count(opened) == log.count(closed) == 1 and
          log.index(opened) < log.index(closed) < log.rfind(b'Goodbye!'),
          'one complete M5 session and normal shutdown required')
    prefix, data = log.split(opened)
    data, suffix = data.split(closed)
    check(MARKER not in prefix+suffix, 'handler outside session')
    frames = []
    rows = []
    for line in data.splitlines():
        if MARKER not in line:
            continue
        # Only known unsigned counters may enter a report. Never repeat
        # a source line or include arbitrary keys in diagnostics.
        body = line.split(MARKER,1)[1]
        pairs = re.findall(rb'(?:^| )(\w+)=([0-9]{1,20})(?= |$)',body)
        row = {k.decode():int(v) for k,v in pairs}
        check(len(pairs) == len(row) and all(k in row for k in FIELDS), 'partial or duplicate counters')
        check(row['id'] > 0, 'invalid frame id')
        if rows and row['id'] != rows[0]['id']:
            check(row['id'] > rows[0]['id'], 'non-monotonic frame ids')
            frames.append(frame(rows))
            rows = []
        rows.append(row)
    if rows:
        frames.append(frame(rows))
    omitted = sum(f['omitted'] for f in frames)
    return dict(status='partial' if omitted else 'observed' if frames else 'no observations',
                omitted=omitted, frames=frames)


def self_test():
    def event(i, ordinal, start, duration, step, nested=0, omitted=0):
        row = dict.fromkeys(FIELDS,0)
        row.update(id=i,display=3,ordinal=ordinal,removed=1,omitted=omitted,start_ns=start,
                   wall_ns=duration,nested_ns=nested,frame_ns=100,network_ns=15)
        row[step+'_ns'] = duration-nested
        return MARKER+' '.join(f'{k}={v}' for k,v in row.items()).encode()+b' private=901\n'
    begin = b'M5 device ready epoch=1\n'
    end = b'M5 device closed frames=4\nGoodbye!'
    pair = event(2,0,1,80,'scan',50)+event(2,1,5,50,'compact')
    burst = b''.join(event(4,i,i*10,8,'walk',omitted=2) for i in range(8))
    result = analyze(begin+pair+burst+end)
    a, b = result['frames']
    check(a['recorded_handler_ms'] == 80/1e6 and a['dominant_step'] == 'compact'
          and not a['partial'] and b['partial'] and result['omitted'] == 2
          and 'private' not in json.dumps(result), 'nested, omitted or privacy regression')
    check(analyze(begin+end)['status']=='no observations', 'empty session regression')
    for bad in (begin+pair, begin+pair+pair+end, begin+burst+pair+end,
                begin+pair.replace(b'walk_ns=0',b'walk_ns=1')+end,
                begin+pair.replace(b'ordinal=1',b'ordinal=2')+end,
                begin+pair.replace(b'nested_ns=50',b'')+end):
        try:
            analyze(bad)
        except ValueError:
            continue
        raise AssertionError('accepted invalid teardown report')
    print('PASS DisableSimulator closure, nested accounting, omissions and partial reports')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log',type=Path,nargs='?')
    parser.add_argument('--self-test',action='store_true')
    args = parser.parse_args()
    if args.self_test:
        self_test()
    elif args.log:
        try:
            print(json.dumps(analyze(args.log.read_bytes()),indent=2))
        except OSError:
            raise SystemExit('Cannot read viewer log') from None
        except ValueError as exc:
            raise SystemExit(str(exc)) from None
    else:
        parser.error('specify one viewer log or --self-test')
