# SPDX-License-Identifier: GPL-3.0-or-later
"""Reproduce the numeric, time-bounded M5 viewer visit aggregate from a local log."""
import argparse
from collections import defaultdict
from datetime import datetime
import json
import math
from pathlib import Path
import re
import statistics


OUTPUT = Path(__file__).resolve().parents[1] / 'evidence/m5-rooftops.json'
# Start at arrival completion and stop before the next teleport request.
START, END = '2026-12-19T23:22:49Z', '2026-12-19T23:45:49Z'
WINDOWS = {
    'earlier_plateau': ('23:33:07', '23:42:18'),
    'before_geometry_increase': ('23:42:18', '23:42:48'),
    'high_geometry': ('23:42:48', '23:43:09'),
    'between_episodes': ('23:43:09', '23:43:39'),
    'slowdown_onset': ('23:43:39', '23:43:49'),
    'lowest_rates': ('23:43:49', '23:44:09'),
    'recovery': ('23:44:09', '23:44:29'),
}
WORLD, ALPHA, RASTER = 'M5 world', 'M5 ordered alpha', 'M5 raster'
BUSY, MEASURE = 'M5 static sample busy', 'M5 stochastic measure'
WORK, PAGES, COVER, PROXY = 'ShadowWorkV1', 'ResidentPagesV1', 'VirtualCoverageV1', 'ProxyCasterV1'
FIELDS = {
    WORLD: 'display draws indices rigged poses lights rejected pending static_eligible static_sources static_switches',
    ALPHA: 'display triangles commands runs missing unverified consistent accepted rejected samples',
    RASTER: 'display samples ranges sources retained shared mesh_bytes compacted',
    BUSY: 'display', MEASURE: 'display samples outputs',
    WORK: 'frames timed missed failed stale fallback fixed poses repeats cpuMs gpuNs',
    PAGES: 'frames slabs committedBytes nvAvailableKiB nvEvictions nvEvictedKiB',
    COVER: 'frames requested incomplete missing',
    PROXY: 'frames lights faces poseMs drawMs builds misses',
}
MEMORY = {
    'Total page KB': 'commit_limit_kib', 'Avail page KB': 'available_commit_kib',
    'Total Physical KB': 'physical_total_kib', 'Avail Physical KB': 'physical_available_kib',
    'PrivateUsage KB': 'private_kib', 'WorkingSetSize KB': 'working_set_kib',
    'Page Fault Count': 'page_faults_cumulative',
}
LENGTH = {'fixed': 3, 'poses': 3, 'cpuMs': 5, 'gpuNs': 5}
PREFIX = re.compile(r'^(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ) (.*)$')
INFO = re.compile(r'^INFO #(Window#|Pipeline#|ProjectorShadows#|FrameWatcher#|) (.*?) : (.*)$')


def check(ok, error):
    if not ok:
        raise ValueError(error)


def read(path):
    records, memory, watcher = defaultdict(list), defaultdict(dict), {}
    first = entered = after = False
    last = START
    with path.open(encoding='utf-8-sig', errors='replace') as source:
        for line in source:
            match = PREFIX.match(line)
            if not match:
                continue
            stamp, text = match.groups()
            if stamp < START:
                check(not entered, 'UTC regressed past the start of the visit')
                first = True
                continue
            if stamp >= END:
                after = True
                break
            check(stamp >= last, 'out-of-order UTC timestamps')
            entered = True
            last, t = stamp, stamp[11:19]
            if text.startswith('<mem>'):
                key, _, value = text[5:].strip().partition(':')
                if key in MEMORY:
                    check(value.strip().isdigit() and MEMORY[key] not in memory[t], 'invalid memory snapshot')
                    memory[t][MEMORY[key]] = int(value)
                continue
            match = INFO.fullmatch(text)
            if not match:
                continue
            category, origin, body = match.groups()
            body = body.strip()
            if category == 'FrameWatcher#':
                m = re.fullmatch(r'(?:initial framerate|slowest framerate for last \d+ seconds) (\d+\.\d+)', body)
                if m:
                    watcher[t] = float(m[1])
                continue
            if not category:
                if origin.endswith(' display_stats'):
                    m = re.match(r'FPS: (\d+\.\d+) SESSION JITTER: ', body)
                    if m:
                        # The first startup count can carry nan jitter. No jitter values are imported.
                        records['fps'].append((t, float(m[1])))
                if origin.endswith(' LLMemory::logMemoryInfo'):
                    m = re.fullmatch(r'Current allocated page size: (\d+\.\d+) MB', body)
                    if m:
                        records['process'].append((t, float(m[1])))
                if origin.endswith(' LLViewerTexture::updateClass'):
                    if body.startswith('Viewer was backgrounded for '):
                        records['background'].append((t, 1))
                    elif body.startswith('Viewer is no longer backgrounded or minimized'):
                        records['background'].append((t, 0))
                continue
            for label, fields in FIELDS.items():
                if not body.startswith(label + ' '):
                    continue
                channel = ('Pipeline#' if label == ALPHA else 'Window#' if label.startswith('M5 ')
                           else 'ProjectorShadows#')
                check(category == channel, 'unexpected counter channel')
                values = {}
                for token in body[len(label)+1:].split():
                    key, _, value = token.partition('=')
                    if key not in fields.split():
                        continue
                    parts = value.split(',')
                    width = LENGTH.get(key, 1) if label == WORK else 1
                    check(key not in values and len(parts) == width, 'invalid counter shape')
                    real = key in ('cpuMs', 'poseMs', 'drawMs')
                    check(all(re.fullmatch(r'\d+(?:\.\d+)?(?:e[+-]?\d+)?' if real else r'\d+', p)
                              for p in parts), 'invalid counter value')
                    total = sum(map(float if real else int, parts))
                    check(math.isfinite(total), 'nonfinite counter')
                    values[key] = total
                check(len(values) == len(fields.split()), 'missing required counter')
                records[label].append((t, values))
                break
    check(first and after, 'log does not span the UTC window')
    check(watcher.keys() == memory.keys() and memory, 'missing Windows memory sample')
    for t, row in memory.items():
        check(len(row) == len(MEMORY) and row['available_commit_kib'] <= row['commit_limit_kib']
              and row['physical_available_kib'] <= row['physical_total_kib'], 'incomplete Windows counters')
        row['watcher_fps'] = watcher[t]
    return records, memory


def validate(records):
    check(len(records['fps']) > 1 and records['process'], 'missing periodic reports')
    for label in (WORLD, RASTER, ALPHA, BUSY, MEASURE):
        displays = [r['display'] for _, r in records[label]]
        check(displays == sorted(set(displays)), 'repeated or regressing display counter')
    world = records[WORLD]
    check(world and len(world) % 2 == 0, 'missing paired geometry samples')
    for i, (_, r) in enumerate(world):
        check(r['display'] == world[0][1]['display'] + 300 * (i // 2) + i % 2, 'broken world cadence')
    alpha = records[ALPHA]
    check(len(alpha) * 2 == len(world), 'unmatched ordered alpha samples')
    for i, (_, r) in enumerate(alpha):
        check(r['accepted'] + r['rejected'] == max(1, 300 * i)
              and r['display'] == world[2*i][1]['display'] - int(i > 0), 'broken alpha cadence')
    check(all(a['accepted'] <= b['accepted'] and a['rejected'] <= b['rejected']
              for (_, a), (_, b) in zip(alpha, alpha[1:])), 'alpha counter reset')
    outcomes = [r['display'] for k in (RASTER, BUSY) for _, r in records[k]]
    check(sorted(outcomes) == [r['display'] for _, r in world if r['static_eligible']],
          'missing or duplicate arena outcome')
    check(all(0 < r['ranges'] <= 64 and r['retained'] + r['shared'] <= r['ranges']
              for _, r in records[RASTER]), 'invalid static draw accounting')
    for k in (WORK, PAGES, PROXY, COVER):
        check(records[k] and all(r['frames'] == 64 for _, r in records[k]), 'incomplete counter block')
    check(all(r['timed'] + r['missed'] == r['frames'] for _, r in records[WORK]), 'timer accounting')
    for k in (PAGES, COVER):
        check([t for t, _ in records[k]] == [t for t, _ in records[WORK]], 'misaligned shadow blocks')
    for key in ('nvEvictions', 'nvEvictedKiB'):
        values = [r[key] for _, r in records[PAGES]]
        check(values == sorted(values), 'driver counter reset')


def span(values):
    return [min(values), max(values)] if values else None


def summarize(records, begin='', end='24:00:00'):
    selected = {k: [r for t, r in rows if begin < t <= end] for k, rows in records.items()}
    world, alpha, rasters = (selected[k] for k in (WORLD, ALPHA, RASTER))
    rates, pages = selected['fps'], selected[PAGES]
    check(rates and pages, 'missing FPS or shadow data in an analysis window')
    old = next((r for t, r in reversed(records[PAGES]) if t <= begin), pages[0])

    def total(k, field):
        return sum(r[field] for r in selected[k])

    def per(k, field, divisor='frames', scale=1):
        count = total(k, divisor)
        return round(total(k, field) / count / scale, 4) if count else None

    def bounds(rows, *keys):
        return {key: span([r[key] for r in rows]) for key in keys}

    return dict(
        nominal_fps=dict(count=len(rates), mean=round(statistics.mean(rates), 3),
                         range=span(rates), **(dict(reports=rates) if len(rates) <= 3 else {})),
        world=dict(rows=len(world), **bounds(world, 'draws', 'indices', 'rigged', 'poses', 'lights',
                                            'static_eligible', 'static_sources', 'static_switches'),
                   pending=total(WORLD, 'pending'), rejected_lamps=total(WORLD, 'rejected'),
                   rows_with_rejections=sum(r['rejected'] > 0 for r in world)),
        ordered_alpha=dict(rows=len(alpha), **bounds(alpha, 'samples', 'triangles', 'commands', 'runs', 'unverified'),
                           consistent=total(ALPHA, 'consistent'), missing=total(ALPHA, 'missing')),
        raster=dict(completed=len(rasters), busy=len(selected.get(BUSY, [])), ranges=total(RASTER, 'ranges'),
                    retained=total(RASTER, 'retained'), shared=total(RASTER, 'shared'),
                    mesh_bytes=total(RASTER, 'mesh_bytes'), repacks=total(RASTER, 'compacted'),
                    zero_upload=sum(r['mesh_bytes'] == 0 for r in rasters),
                    covered=sum(r['samples'] > 0 for r in rasters)),
        local_shadows=dict(updates=total(WORK, 'frames'), timed=total(WORK, 'timed'),
                           fixed_calls_per_update=per(WORK, 'fixed'), repeats=total(WORK, 'repeats'),
                           pose_calls=total(WORK, 'poses'),
                           cpu_ms_per_update=per(WORK, 'cpuMs'), gpu_ms_per_timed_update=per(WORK, 'gpuNs','timed',1e6),
                           stale=total(WORK, 'stale'), failed=total(WORK, 'failed'), fallback=total(WORK, 'fallback'),
                           requested=total(COVER, 'requested'), missing=total(COVER, 'missing'),
                           incomplete=total(COVER, 'incomplete')),
        proxy=dict(updates=total(PROXY, 'frames'), pose_ms_per_update=per(PROXY, 'poseMs'),
                   draw_ms_per_update=per(PROXY, 'drawMs'), lamp_visits_per_update=per(PROXY, 'lights'),
                   faces_per_update=per(PROXY, 'faces'), builds=total(PROXY, 'builds'), misses=total(PROXY, 'misses')),
        memory=dict(**bounds(pages, 'slabs', 'committedBytes', 'nvAvailableKiB'),
                    eviction_count_delta=pages[-1]['nvEvictions'] - old['nvEvictions'],
                    evicted_kib_delta=pages[-1]['nvEvictedKiB'] - old['nvEvictedKiB']))


def seconds(t):
    return int((datetime.fromisoformat(START[:11]+t+'Z') - datetime.fromisoformat(START)).total_seconds())


def report(path):
    records, memory = read(path)
    validate(records)
    windows = {key: dict(endpoints_utc=[a, b], **summarize(records, a, b)) for key, (a,b) in WINDOWS.items()}
    blocks = records[PAGES]
    gap, left, right = max((seconds(b)-seconds(a), a, b) for (a, _), (b, _) in zip(blocks, blocks[1:]))
    eviction, start, finish = max((r['nvEvictedKiB']-l['nvEvictedKiB'], a, b)
                                  for (a, l), (b, r) in zip(blocks, blocks[1:]))
    full = records['fps'][1:]
    slow = min(full, key=lambda x: x[1])
    check(left < slow[0] <= right, 'lowest complete report outside longest block')
    previous = max(t for t, _ in records[WORLD] if t < slow[0])
    following = min(t for t, _ in records[WORLD] if t > slow[0])
    adjacent = {t: span([r['draws'] for stamp, r in records[WORLD] if stamp == t])
                for t in (previous, following)}
    pairs = {r['display']: r for _, r in records[RASTER]}
    second = [pairs[k] for k in pairs if k-1 in pairs]
    available = [r['available_commit_kib'] for r in memory.values()]
    return dict(spdx='GPL-3.0-or-later', start_utc=START, end_exclusive_utc=END,
                visit=summarize(records), windows=windows,
                full_nominal_rates=dict(count=len(full), below_25=sum(fps < 25 for _, fps in full),
                                        at_least_30=sum(fps >= 30 for _, fps in full),
                                        mean=round(statistics.mean(fps for _, fps in full), 3)),
                longest_block=dict(start_utc=left, end_utc=right, elapsed_seconds=gap,
                                   lowest_full_report_utc=slow[0], nominal_fps=slow[1],
                                   adjacent_draw_counts_utc=adjacent,
                                   world_samples_in_lowest_report=sum(0 <= seconds(slow[0])-seconds(t) < 10
                                                                      for t,_ in records[WORLD])),
                largest_eviction_block=dict(start_utc=start, end_utc=finish, evicted_kib_delta=eviction,
                    overlapping_nominal_fps={t: rate for t, rate in full
                                             if t > start and seconds(t)-10 < seconds(finish)}),
                arena_second_of_completed_pairs=dict(count=len(second), ranges=sum(r['ranges'] for r in second),
                    retained=sum(r['retained'] for r in second), zero_upload=sum(r['mesh_bytes']==0 for r in second)),
                alpha_cumulative={k: records[ALPHA][-1][1][k] for k in ('accepted','rejected')},
                stochastic_measure_announcements=len(records[MEASURE]),
                windows_memory=dict(snapshots_utc=memory, samples=len(available),
                    commit_below_1_gib=sum(v < 1024**2 for v in available),
                    commit_below_512_mib=sum(v < 512*1024 for v in available),
                    process_page_usage_mib=span([value for _,value in records['process']]),
                    process_page_reports=len(records['process'])),
                texture_background_transitions_utc=records['background'],
                scope=[
                    'UTC subwindows exclude the left and include the right endpoint. Ranges give minimum and maximum. '
                    'Block counters use report time. A block can start before its window.',
                    'FPS divides the recent frame count by ten. The whole-visit range includes a partial startup '
                    'report. The lowest full report skips it. These are nominal rates, without motion labels.',
                    'World rows are two adjacent displays every 300. Ordered alpha normally reports one display '
                    'earlier. World rejections count extracted lamps. Sparse geometry cannot describe every frame.',
                    'Unverified alpha entries lack texture metadata. Missing counts sampled draws with a zero GL '
                    'texture name, including possible list holes. Consistent pass counts cannot certify '
                    'texture availability or final image equivalence.',
                    'Arena results cover bounded position-only draws in a private target. Retained means an existing '
                    'byte-identical range. Shared means reuse within a new upload. Busy samples skipped submission.',
                    'Local shadow CPU and GPU stages use separate denominators. Proxy CPU counters have their own '
                    '64-update cadence. Repeats count fixed draws on consecutive frames regardless of cause. '
                    'GPU queries can miss updates. These do not partition a frame.',
                    'NVX counters include other allocations. Deltas use the last preceding block or first available '
                    'sample. Committed bytes describe the shadow pool. Windows commit is a separate resource.',
                    'Windows snapshots are selected at startup and new rolling low rates, not regular intervals. '
                    'The page counters describe the current commit limit and availability to this process. '
                    'Fault counts include soft faults. Sparse observations cannot establish cause or time at a limit.',
                    'Texture background flags record entering (1) and leaving (0) reduced texture usage. '
                    'The log cannot establish walking speed, foreground state throughout or the stall source.'
                ])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--record', action='store_true')
    mode.add_argument('--verify', action='store_true')
    args = parser.parse_args()
    result = report(args.log)
    text = json.dumps(result, indent=2, allow_nan=False) + '\n'
    if args.record:
        OUTPUT.write_text(text, encoding='utf-8', newline='\n')
    check(OUTPUT.read_text(encoding='utf-8') == text, 'aggregate changed')
    print('PASS', result['visit']['world']['rows'], 'world samples,', result['longest_block']['elapsed_seconds'],
          'seconds between the most widely spaced shadow counter reports')
