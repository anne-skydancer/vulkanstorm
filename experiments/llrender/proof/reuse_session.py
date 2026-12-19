# SPDX-License-Identifier: GPL-3.0-or-later
"""Reproduce the anonymous 19 December direct avatar reuse session report."""
import argparse
from collections import Counter
import json
from pathlib import Path
from statistics import median

import reuse_walk as rw
import shadow_work as sw
import virtual_walk as vw
from replay import require

TARGET = vw.TARGET.with_name('reuse-session.json')


def summarize(blocks):
    out = vw.summarize(blocks)
    work = sum((b['work'] for b in blocks), Counter())
    n, fixed = out['updates'], out['fixed_calls']
    ns = {stage:work['gpuNs.'+stage] for stage in sw.STAGES}
    require(out['timed']+out['unavailable'] == n and
            round(sum(ns.values())/out['timed']/1e6, 5) == out['total_gpu_ms'],
            'incorrect GPU sample weighting')
    # Each successful fixed call has one cause and one first source. The
    # repeat flag is independent. Bound its intersection within each block.
    low = high = 0
    for b in blocks:
        w = b['work']
        repeated, moved = w['repeats'], w['sources.move']
        low += max(0, repeated+moved-sum(w['fixed.'+k] for k in sw.KINDS))
        high += min(repeated,moved)
    out.update(gpu_ns=ns, fixed_by_family={k:round(work['fixed.'+k]/n,4) for k in sw.KINDS},
               fixed_causes={k:work['causes.'+k] for k in sw.CAUSES},
               fixed_sources={k:work['sources.'+k] for k in sw.HOOKS},
               fixed_repeated_pct=round(100*out['fixed_repeated']/fixed,4),
               fixed_source_move_pct=round(100*out['fixed_source_move']/fixed,4),
               fixed_both_repeat_and_move_bounds=[low,high])
    require(0 <= low <= high <= fixed == sum(out['fixed_causes'].values()) ==
            sum(out['fixed_sources'].values()), 'fixed pass accounting')
    if not all('ranges' in b for b in blocks):
        return out
    counts = Counter()
    for b in blocks:
        counts.update(b['ranges'])
    total, skipped = counts['inputTriangles'], counts['skippedTriangles']
    counts['submittedTriangles'] = total-skipped
    require(counts['frames'] == n and total >= skipped and
            counts['draws'] == counts['poses']+counts['hits']+counts['fallbackDraws'],
            'range accounting')
    out['rigged_ranges'] = dict(counts, skipped_pct=round(100*skipped/total,4) if total else None)
    out['triangles_per_update'] = {k:round(counts[k+'Triangles']/n,4) for k in ('input','skipped','submitted')}
    return out


def late(rows, fps, summary):
    # Bound the last three complete blocks by the preceding publication.
    start = rows[-4]['end_s']
    ends = [r['end_s'] for r in rows[-3:]]
    rates = [f for t,f in fps if start < t <= ends[-1]]
    require(summary['updates'] == 192 and rates, 'incomplete late window')
    return dict(previous_block_end_s=start, block_ends_s=ends, reported_fps_samples=len(rates),
                reported_fps_median=round(median(rates),3), reported_fps_min=min(rates), **summary)


def review(log):
    lines = log.read_text(encoding='utf-8',errors='replace').splitlines(keepends=True)
    audit = rw.summarize(lines)
    require(audit['passed'] and audit['startup_seen'] and audit['goodbye_seen'] and
            not audit['discarded_final_records'] and audit['blocks'] == 10 and
            any('vulkanstorm-reuse.exe' in s for s in lines) and
            any('512 interior, atlas 32768, slots 976' in s for s in lines), 'wrong or incomplete run')
    blocks, fps, quit_at = vw.read(log,False)
    full, tail = blocks[:-1], blocks[-1]
    events = [s for s in lines if any(tag in s for tag in rw.ORDER)]
    require(len(full) == 10 and len(events) == 41 and sw.TAG in events[-1] and
            tail['work']['frames'] == 48 and full[-1]['end'] < quit_at <= tail['end'],
            'unexpected release interval')
    for i,b in enumerate(full):
        group = events[4*i:4*i+4]
        require(all(tag in s for tag,s in zip(rw.ORDER,group,strict=True)) and
                len({vw.stamp(s) for s in group}) == 1 and sw.decode(group[1]) == b['work'],
                'unaligned reports')
        b['coverage'] = rw.decode(rw.PAGES,group[3])
        b['ranges'] = rw.decode(rw.REUSE,group[2])
    rows = [dict(end_s=b['end'],**summarize([b])) for b in full]
    require([b['end_s'] for b in rows[-4:]] == [107,125,143,160], 'unexpected late interval')
    total = summarize(full)
    require(total['rigged_ranges'] == audit['rigged_ranges'] and
            total['gpu_ns'] == audit['all_shadow_work']['gpuNs'] and
            dict(total['coverage'],frames=total['updates'],peakSlabs=total['peak_slabs']) ==
            audit['requested_faces'], 'session totals disagree with stream audit')
    prior = json.loads(vw.TARGET.read_bytes())
    prior_rows = [b for b in prior['blocks'] if b['updates'] == 64]
    return dict(spdx='GPL-3.0-or-later', date_utc='2026-12-19', scope=audit['scope'],
                quit_requested_s=quit_at, full=total, checks=audit['checks'],
                wide_snapshots=dict(count=len(full),**audit['wide_last_update_samples']),
                late_high_demand=late(rows,fps,summarize(full[-3:])),
                previous_virtual_late_high_demand=late(prior_rows,prior['reported_fps'],prior['late_high_demand']),
                partial_work_only=dict(end_s=tail['end'],**summarize([tail])),
                work_including_shutdown=summarize(blocks), blocks=rows,
                reported_fps=[p for p in fps if p[0] <= quit_at],
                limits=audit['limits']+[
                    'Times are whole seconds since final teleport. Endpoints denote publication. '
                    'FPS samples use nominal ten-second intervals and may overlap a window boundary.',
                    'Each late window comprises three complete blocks. The earlier virtual-walk.json '
                    'session had different face demand and scene content. This comparison cannot isolate reuse.',
                    'GPU milliseconds are per timed update. Counts per update and CPU means include all updates. '
                    'CPU and GPU overlap. Neither measures the entire frame.',
                    'Repeat means the same fixed face was drawn on consecutive frames. Move is a dirty source. '
                    'Mover is a separate cause. Their counters do not identify individual objects.',
                    'Rigged poses count range evaluations. Shadow pose calls count successful dynamic face passes. '
                    'The first block recorded no rigged input. Wide snapshots sample only the last update.'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log',type=Path)
    parser.add_argument('--record',action='store_true',help='write anonymous evidence before verifying it')
    args = parser.parse_args()
    report = review(args.log)
    data = json.dumps(report,indent=2,allow_nan=False)+'\n'
    if args.record:
        TARGET.write_text(data,encoding='utf-8',newline='\n')
    require(TARGET.read_text(encoding='utf-8') == data, 'reuse session evidence changed')
    window = report['late_high_demand']
    print(window['updates'],'updates,',window['timed'],'timed,',window['total_gpu_ms'],'ms local shadows,',
          window['triangles_per_update']['submitted'],'rigged triangles submitted per update')
