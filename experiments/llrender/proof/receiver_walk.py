# SPDX-License-Identifier: GPL-3.0-or-later
"""Reproduce anonymous stage costs and receiver coverage from the 19 December direct log."""
import argparse
from datetime import datetime
import json
from pathlib import Path
import re
from statistics import median

from replay import require, sha
import shadow_work as sw

TARGET = Path(__file__).resolve().parents[1]/'evidence'/'receiver-walk.json'
# UTC seconds after midnight. The two MP4 starts and durations come from
# container metadata. No video, chat, user names or asset identifiers are read
# into the result. The settled interval begins one minute after arrival.
LONG_START = 22*60+56
WINDOWS = dict(settled=(15*60+45, 26*60+13),
               short=(21*60+25, 21*60+25+33.866633),
               long=(LONG_START, LONG_START+165.9),
               main_floor=(LONG_START, LONG_START+84),
               terrace=(LONG_START+92, LONG_START+165.9))
FPS = re.compile(r'FPS: (\d+\.\d+) SESSION JITTER')
WARNINGS = dict(shadow='shadow', shader='shader', gl_invalid='GL_INVALID',
                missing_image='Marking image as missing', material_load='Error getting material asset data',
                bake_weight='differs from expected', wgl_render_texture='No ARB WGL render texture')


def second(line):
    t = datetime.fromisoformat(line[:20])
    require(line[:11] == '2026-12-19T' and line[19] == 'Z' and not t.hour, 'wrong log date or time')
    return t.minute*60+t.second


def enclosed(samples, limits):
    # Timestamps have one-second resolution. Accept an entire interval only
    # when the preceding boundary is inside and even the latest possible
    # end is in range. Shadow flushes and FPS reports use separate clocks.
    lo, hi = limits
    return [(prev,end,value) for (prev,_),(end,value) in zip(samples,samples[1:])
            if lo <= prev <= end and end+1 <= hi]


def lower(rows, *fields):
    # In each block the fields are marginals on the same set of fixed calls.
    # Count calls left even if the complement of every field were disjoint.
    def intersection(row):
        fixed = sum(row['fixed.'+k] for k in sw.KINDS)
        require(all(0 <= row[k] <= fixed for k in fields), 'marginal outside fixed universe')
        return max(0, sum(row[k] for k in fields)-(len(fields)-1)*fixed)
    return sum(map(intersection, rows))


def report(blocks, fps, warnings, limits=None):
    times = {}
    if limits:
        times['start_s_utc'], times['end_s_utc'] = limits
        shadow = enclosed(blocks, limits)
        rates = enclosed(fps, limits)
        require(shadow and rates, 'no complete reporting intervals')
        times['shadow_boundaries_s'] = [shadow[0][0], shadow[-1][1]]
        times['fps_boundaries_s'] = [rates[0][0], rates[-1][1]]
        lines = [s for _,_,s in shadow]
        samples = [v for _,_,v in rates]
        warnings = [(t,s) for t,s in warnings if limits[0] <= t and t+1 <= limits[1]]
    else:
        lines = [line for _,line in blocks]
        samples = [v for _,v in fps]
    counts = {key:sum(pattern.lower() in s.lower() for _,s in warnings)
              for key,pattern in WARNINGS.items()}
    rows = [sw.decode(line) for line in lines]
    t = sw.summarize(lines)
    fixed = sum(t['fixed'].values())
    require(t['timed'] > 0 and fixed > 0 and t['calls']['before_pose'] > 0, 'empty phase')
    minimum = dict(move_before_pose=lower(rows,'sources.move','calls.before_pose'),
                   move_wide_before_pose=lower(rows,'sources.move','base.wide'),
                   repeated_move_wide_before_pose=lower(rows,'sources.move','base.wide','repeats'))
    pct = dict(move=t['sources']['move'], repeated=t['repeats'], before_pose=t['calls']['before_pose'],
               wide=t['fixed']['wide'], **{'minimum_'+k:v for k,v in minimum.items()})
    per_update = dict(fixed=t['fixed_calls_per_update'], pose=t['calls']['pose']/t['frames'],
                      boxes=t['boxes']/t['frames'], active=t['active']/t['frames'],
                      extra_texels=t['extra']/t['frames'])
    gpu = t['gpu_ms_per_timed_update']
    gpu['all_fixed'] = round(sum(t['gpuNs'][k] for k in sw.STAGES[:-1])/1e6/t['timed'],5)
    gpu['total'] = round(sum(t['gpuNs'].values())/1e6/t['timed'],5)
    return dict(**times, blocks=t['blocks'], updates=t['frames'], timed=t['timed'], missed=t['missed'],
                fps=dict(reports=len(samples), minimum=min(samples), median=round(median(samples),3),
                         maximum=max(samples), at_least_25=sum(v>=25 for v in samples)),
                selected_warning_counts=counts,
                receiver={k:t[k] for k in ('active','retained','promoted','under','extra')},
                integrity={k:t[k] for k in ('stale','fallback','failed')},
                changes={k:t[k] for k in ('boxes','global','hits','repeats')},
                fixed_calls=fixed, calls=t['calls'], fixed=t['fixed'], before_pose=t['base'], poses=t['poses'],
                causes=t['causes'], sources=t['sources'], minimum_intersections=minimum,
                percent_of_fixed={k:round(100*v/fixed,4) for k,v in pct.items()},
                mean_per_update={k:round(v,5) for k,v in per_update.items()},
                cpu_draw_ms_per_update={k:round(v/t['frames'],5) for k,v in t['cpuMs'].items()},
                gpu_ms_per_timed_update=gpu)


def events(blocks, windows):
    fields = ['causes.new','causes.resize','stale','under','fallback','failed']
    result = dict(updates_per_block=64, columns=['previous_flush_s_utc','flush_s_utc',
                  'previous_flush_s_clip','flush_s_clip','new','resize','stale','under','fallback','failed'])
    for label in ('short','long'):
        start = WINDOWS[label][0]
        rows = []
        for a,b,line in enclosed(blocks, WINDOWS[label]):
            row = sw.decode(line)
            require(row['frames'] == 64, 'partial event block')
            rows.append([a,b,a-start,b-start,*(row[k] for k in fields)])
        result[label] = rows
    for label in ('short','long','main_floor','terrace'):
        lo,hi = WINDOWS[label]
        rows = [r for r in result['short' if label == 'short' else 'long']
                if lo <= r[0] and r[1]+1 <= hi]
        t = windows[label]
        expected = [t['causes']['new'],t['causes']['resize'],t['integrity']['stale'],
                    t['receiver']['under'],t['integrity']['fallback'],t['integrity']['failed']]
        require(len(rows)*64 == t['updates'] and
                [sum(r[i] for r in rows) for i in range(4,10)] == expected, 'event totals disagree')
    return result


def measure(log):
    data = log.read_bytes()
    lines = data.decode('utf-8',errors='replace').splitlines()
    flags = ('vulkanstorm-receiver.exe','Local shadow policy current pose, all casters, grouped by lamp',
             'Whole avatar shadow detail enabled, maximum 512 floor',
             'projector shadow pool: two 8192x8192 depth atlases', 'Goodbye')
    require(all(any(marker in s for s in lines) for marker in flags), 'unrecognized receiver session')
    blocks = [(second(s),s) for s in lines if sw.TAG in s]
    fps = [(second(s),float(m[1])) for s in lines if (m:=FPS.search(s))]
    warnings = [(second(s),s) for s in lines if s[20:].startswith((' WARNING ', ' ERROR ', ' FATAL '))]
    require(all(a <= b for series in (blocks,fps) for (a,_),(b,_) in zip(series,series[1:])),
            'unordered log boundaries')
    require(all(sw.decode(s)['frames'] == 64 for _,s in blocks[:-1]), 'unexpected partial block')
    prior = json.loads(TARGET.with_name('fixed-budget.json').read_bytes())['combined']
    windows = {key:report(blocks,fps,warnings,v) for key,v in WINDOWS.items()}
    return dict(spdx='GPL-3.0-or-later', log_sha256=sha(data), atlas_side=8192,
                full=report(blocks,fps,warnings), **windows, event_blocks=events(blocks,windows),
                previous_tracy=dict(matched=prior['matched'], mean_fixed_calls=prior['fixed']['mean_calls'],
                                    mean_fixed_gpu_ms=prior['fixed']['gpu_ms']['mean'],
                                    mandatory_gpu_lower_bound_ms=prior['mandatory']['gpu_ms']['mean']),
                limits=[
                    'Direct receiver process name and startup policy from the log. The log does not attest the executable hash. Full includes arrival and loading. Settled excludes the first minute after the last completed arrival and the final quit interval.',
                    'Times are UTC seconds from midnight. MP4 windows use supplied metadata. Accept only complete reporting intervals, allowing a full second of rounding at the end. Boundaries are log flush times. GPU results use timed updates only. No individual update or video frame can be identified.',
                    'FPS is the viewer count divided by ten, even on delayed reports. No movement flag. Warning counts cover selected messages only. The log cannot tie assets to specific surfaces.',
                    'First pending source is retained until the fixed draw. Move denotes a previous-extent notification from markMoved, without proof of a transform change. Repeats refer to the same tile in consecutive viewer frames. The minimum intersections use a separate complement bound in every block.',
                    'Active and retained count faces over updates. Promoted counts retained faces above ordinary width. Under measures active misses of assigned targets. The log lacks actual widths and an independent image comparison.',
                    'GPU intervals include submission gaps, copies and setup. CPU values sum measured draw costs. The previous Tracy intervals only enclosed renderShadow and have different profiling overhead. The sessions, routes and loads differ. No paired speedup or GPU cost by source can be inferred.',
                    'Main floor covers 0 to 84 seconds of the long clip. Terrace covers 92 to 165.9 seconds. Both omit the doorway and any straddling reports. Event rows use previous and current flush timestamps in UTC seconds and seconds relative to each clip. New and resize are recorded fixed draw causes. A pending cause can take precedence over a simultaneous resize.'
                ])


def checks():
    require(enclosed([(9,0),(10,1),(14,2),(15,3)],(10,15.9)) == [(10,14,2)], 'window boundaries')
    row = {'fixed.'+k:0 for k in sw.KINDS}
    row.update({'fixed.wide':10, 'base.wide':9, 'sources.move':7, 'repeats':8})
    empty = {**row,'base.wide':0,'repeats':0}
    require(lower([row,empty],'base.wide','sources.move','repeats') == 4, 'intersection lower bound')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    checks()
    result = measure(args.log)
    if args.record:
        TARGET.write_text(json.dumps(result, indent=2, allow_nan=False)+'\n', encoding='utf-8', newline='\n')
    require(result == json.loads(TARGET.read_bytes()), 'receiver walk evidence drift')
    for label in ('full',*WINDOWS):
        t = result[label]
        print(label,t['updates'],t['fps'],t['gpu_ms_per_timed_update'],t['minimum_intersections'])
