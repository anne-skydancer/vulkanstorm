# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure viewer volume construction in an existing Tracy CPU trace."""
import argparse
from bisect import bisect_right
import csv
import hashlib
import json
from pathlib import Path
import subprocess

import numpy as np


EVIDENCE = Path(__file__).resolve().parents[1] / 'evidence'
OUTPUT = EVIDENCE / 'mesh-build.json'
ACTIVE = 'rebuildMesh - gen draw info'
FLUSH = 'rebuildMesh - flush'
CACHE = 'LLVolumeFace::cacheOptimize'
UPLOAD = 'glBufferSubData'
CULL = 'LLSpatialPartition::cull'
GROUP = ('LLVolumeGeometryManager::rebuildGeom', ACTIVE)
VOLUME = GROUP + ('LLVolumeGeometryManager::genDrawInfo', 'LLFace::getGeometryVolume',
                  'LLVOVolume::updateGeometry')
CONSTRUCTION = VOLUME + ('LLVOVolume::setVolume', 'LLVolume::createVolumeFaces', 'LLVolume::generate')
SUMMARY_ONLY = ('LLVolumeGeometryManager::rebuildMesh', 'LLViewerOctreeCull::traverse')


def check(condition, message):
    if not condition:
        raise ValueError(message)


def export(tool, trace, *options):
    # Discard names of source files and threads. The aggregate never needs them.
    with subprocess.Popen([tool, *options, trace], stdout=subprocess.PIPE,
                          text=True, encoding='utf-8-sig', errors='replace') as proc:
        yield from csv.DictReader(proc.stdout)
        check(proc.wait() == 0, 'Tracy export failed')


def stats(values):
    return {key: round(float(value), 6) for key, value in zip(
        ('mean', 'p50', 'p95', 'p99', 'max'),
        (np.mean(values), *np.percentile(values, (50, 95, 99)), np.max(values)))}


def union_ns(intervals):
    """Elapsed time covered by at least one interval, counting nested zones once."""
    end = total = 0
    for left, right in sorted(intervals):
        total += max(0, right - max(left, end))
        end = max(end, right)
    return total


def run(tool, trace):
    with trace.open('rb') as data:
        digest = hashlib.file_digest(data, 'sha256').hexdigest()
    frames = [row for row in export(tool, trace, '-u', '-f', 'FTM_FRAME')
              if row['name'] == 'FTM_FRAME']
    frames.sort(key=lambda row: int(row['ns_since_start']))
    check(frames and len({row['thread'] for row in frames}) == 1, 'need single-thread frame markers')
    main = frames[0]['thread']
    starts = [int(row['ns_since_start']) for row in frames]
    widths = [int(row['exec_time_ns']) for row in frames]
    ends = [a + w for a, w in zip(starts, widths)]
    check(min(widths) > 0 and all(a <= b for a, b in zip(ends, starts[1:])), 'invalid frame windows')

    details = (FLUSH, UPLOAD, CACHE, CULL, 'notify loaded meshes', 'LLSkinningUtil::updateRiggingInfo',
               'genDrawInfo - allocate', 'rebuildGeom - face list')
    labels = CONSTRUCTION + details
    raw = {}
    for row in export(tool, trace):
        key = row['name']
        if key in labels + SUMMARY_ONLY:
            check(key not in raw, 'ambiguous zone ' + key)
            raw[key] = dict(calls=int(row['counts']), inclusive_ns=int(row['total_ns']))
    check(all(k in raw for k in labels + SUMMARY_ONLY), 'missing required CPU zones')

    zones = {k: [[] for _ in frames] for k in labels}
    workers = {k: [] for k in labels}
    outside = {k: [] for k in labels}
    # A full ungrouped export would expand millions of nested traversal records.
    # Filter by substring, then insist on exact labels and matching raw totals.
    for prefix in (*VOLUME, 'LLVolume::', 'LLVOVolume::setVolume', *details):
        for row in export(tool, trace, '-u', '-f', prefix):
            name = row['name']
            if name not in zones:
                continue
            start, length = int(row['ns_since_start']), int(row['exec_time_ns'])
            check(length >= 0, 'negative duration')
            if row['thread'] != main:
                workers[name].append(length)
                continue
            i = bisect_right(starts, start) - 1
            if i < 0 or start + length > ends[i]:
                outside[name].append(length)
            else:
                zones[name][i].append((start, start + length))

    def elapsed(names):
        return stats([union_ns(iv for group in groups for iv in group) / 1e6
                      for groups in zip(*(zones[k] for k in names))])

    results = {}
    for k in labels:
        calls = sum(map(len, zones[k]))
        duration = sum(b - a for frame in zones[k] for a, b in frame)
        check(calls + len(workers[k]) + len(outside[k]) == raw[k]['calls']
              and duration + sum(workers[k]) + sum(outside[k]) == raw[k]['inclusive_ns'],
              'aggregate and individual exports disagree for ' + k)
        results[k] = dict(main_calls=calls, main_excluded=len(outside[k]),
                          main_calls_per_frame=stats([len(x) for x in zones[k]]),
                          main_union_ms=elapsed([k]), other_calls=len(workers[k]),
                          other_inclusive_ns=sum(workers[k]))
        if workers[k]:
            results[k]['other_ms_per_call'] = stats(np.array(workers[k]) / 1e6)

    series = {'groups': GROUP, 'volume': VOLUME, 'construction': CONSTRUCTION,
              'volume_and_all_subdata': VOLUME + (UPLOAD,)}
    return dict(spdx='GPL-3.0-or-later', trace_sha256=digest, frame_count=len(frames),
                frame_ms=stats(np.array(widths) / 1e6), whole_capture=dict(sorted(raw.items())),
                zones=results, combined={key: dict(zones=list(names), main_union_ms=elapsed(names))
                                         for key, names in series.items()},
                scope=['Main thread is the thread emitting FTM_FRAME. Include only fully enclosed '
                       'CPU intervals and retain zero-cost frames. Percentiles use linear interpolation.',
                       'Whole capture counts include every thread and incomplete frame edges. '
                       'Inclusive durations can overlap. Other-thread durations are per call.',
                       'Main unions count each interval once, including nested work and waits. '
                       'No GPU timing, stall attribution or projected savings.'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('trace', type=Path)
    parser.add_argument('--exporter', type=Path, required=True, help='tracy-csvexport executable')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--record', action='store_true')
    mode.add_argument('--verify', action='store_true')
    args = parser.parse_args()
    check(union_ns([]) == 0 and union_ns([(10, 30), (5, 20), (13, 14), (40, 45)]) == 30,
          'interval union failed')
    result = run(args.exporter.resolve(strict=True), args.trace.resolve(strict=True))
    if args.record or args.verify:
        pin = json.loads((EVIDENCE / 'resident-profile.json').read_bytes())['trace']
        check(result['trace_sha256'] == pin['trace_sha256']
              and result['frame_count'] == pin['ftm']['frames'], 'different reference trace')
        if args.record:
            OUTPUT.write_text(json.dumps(result, indent=2, allow_nan=False) + '\n',
                              encoding='utf-8', newline='\n')
        check(result == json.loads(OUTPUT.read_bytes()), 'aggregate evidence changed')
        print('PASS', result['frame_count'], 'frames, construction ms',
              result['combined']['construction']['main_union_ms'])
    else:
        print(json.dumps(result, indent=2, allow_nan=False))
