# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify an exhaustive current-pose walk. Only aggregate numerical evidence leaves the session."""
import argparse
from collections import Counter
import csv
from hashlib import sha256
import io
import json
from pathlib import Path

from replay import require
import schedule_walk
from whole_report import HEADER


EXHAUSTIVE = ('full','caster_visits','body_dispatches')


def ledger(data):
    """Reject the earlier budgeted scheduler before decoding a large pixel stream."""
    reader = csv.DictReader(io.StringIO(data.decode('utf-8-sig')))
    required = {'display','mode',*schedule_walk.COUNTERS,*schedule_walk.DETAIL,*EXHAUSTIVE}
    require(required.issubset(reader.fieldnames or []),'missing exhaustive scheduler columns')
    if 'body_draws' in reader.fieldnames:
        required.add('body_draws')
    result = []
    for row in reader:
        require(None not in row and None not in row.values(),'incomplete scheduler record')
        require(int(row['display'])==len(result)+1,'discontinuous scheduler displays')
        values = {k:int(row[k]) for k in required if k!='mode'}
        require(values['full']==1,'expected exhaustive current-pose scheduler')
        require(min(values.values())>=0,'negative scheduler counter')
        result.append(dict(values,mode=row['mode']))
    require(result,'no scheduler displays')
    return result


def headers(path,expected):
    """Include geometry-only rows even on a display without a pool pass.

    The shared analyser validates the payload and computes exact pixel statistics.
    Recheck its digest while collecting the visibility and omission boundaries.
    """
    rows = {}
    if expected is None:
        require(not path.exists(),'unexpected avatar stream')
        return rows
    with path.open('rb') as stream:
        magic = stream.read(8)
        require(magic==b'M1WA\x01\0\0\0','unknown whole-avatar stream')
        digest = sha256(magic)
        while raw:=stream.read(HEADER.size):
            require(len(raw)==HEADER.size,'short avatar header')
            h = HEADER.unpack(raw)
            d,n = h[0],h[4]
            require(n<=4194304 and d not in rows,'bad avatar record')
            digest.update(raw)
            data = stream.read(16*n)
            require(len(data)==16*n,'short avatar record')
            digest.update(data)
            rows[d] = dict(visible=n,candidates=h[7],omitted=h[8],lamps=h[9],skipped=h[10],
                           frame=h[1],size=h[2:4],opaque=0)
            if n and not h[9]:
                # The renderer can submit an additional display without
                # advancing the viewer frame or scheduling new shadows.
                import numpy as np
                packed = np.frombuffer(data,'<u4')[::4]
                rows[d]['opaque'] = int(np.count_nonzero(packed & (1<<30)))
    require(digest.hexdigest()==expected,'avatar data changed during analysis')
    return rows


def coverage(plan,rows):
    """Unknown and measured-empty are distinct. Missing boundaries are never trimmed."""
    count = len(plan)
    missing = count-len(rows)
    first = min(rows)-1 if rows else 0
    last = count-max(rows) if rows else 0
    visible = [e for e in plan if rows.get(e['display'],{}).get('visible')]
    start = visible[0]['display'] if visible else count+1
    startup = [e for e in plan if e['display']<start and e['display'] in rows]
    startup_ids = {e['display'] for e in startup}
    unobserved = [e['display'] for e in visible if e['mode']!='measure']
    repeated = [d for d in unobserved if d-1 in rows and plan[d-2]['mode']=='measure' and
                rows[d]['frame']==rows[d-1]['frame'] and rows[d]['size']==rows[d-1]['size']]
    return dict(raw_displays=len(rows),missing=missing,missing_first=first,missing_last=last,
                missing_interior=missing-first-last if rows else 0,all_missing=not rows,
                empty_displays=len(rows)-len(visible),startup_empty=len(startup),
                startup_invalid_faces=sum(e['invalid'] for e in startup),
                startup_omitted_faces=sum(rows[d]['omitted'] for d in startup_ids),
                visible_displays=len(visible),
                visible_without_update=len(unobserved),repeated_without_update=len(repeated),
                terminal_repeat=count in repeated,
                visible_pixels_without_update=sum(rows[d]['visible'] for d in unobserved),
                opaque_pixels_without_update=sum(rows[d]['opaque'] for d in unobserved),
                visible_without_lamps=sum(rows[e['display']]['lamps']==0 for e in visible),
                visible_without_candidates=sum(rows[e['display']]['candidates']==0 for e in visible),
                visible_omitted_faces=sum(rows[e['display']]['omitted'] for e in visible),
                visible_invalid_faces=sum(e['invalid'] for e in visible),
                visible_unselected_faces=sum(e['faces']-e['selected'] for e in visible),
                incomplete_visible_groups=sum(e['groups']!=e['lamps'] for e in visible),
                visible_caster_visits=sum(e['caster_visits'] for e in visible),
                visible_body_dispatches=sum(e['body_dispatches'] for e in visible),
                visible_without_body_dispatch=sum(e['body_dispatches']==0 for e in visible),
                visible_body_draws=sum(e['body_draws'] for e in visible) if 'body_draws' in plan[0] else None,
                visible_without_body_draw=sum(e['body_draws']==0 for e in visible)
                                          if 'body_draws' in plan[0] else None,
                visible_dispatch_without_draw=sum(e['body_dispatches']>0 and e['body_draws']==0 for e in visible)
                                              if 'body_draws' in plan[0] else None)


def analyse(folder):
    """Return evidence even for a failed comparison. Invalid inputs raise ValueError."""
    folder = Path(folder)
    packets = folder/'packets'
    path = packets/'schedule.csv'
    require(path.is_file(),'missing exhaustive scheduler data')
    data = path.read_bytes()
    plan = ledger(data)
    report = schedule_walk.analyse(folder)
    require(sha256(data).hexdigest()==report['schedule_sha256'],'schedule changed during analysis')
    require(report['cuts']['linear_luma']==.01,'unexpected paired luminance threshold')
    rows = headers(packets/'whole.bin',report['whole_sha256'])
    observed = coverage(plan,rows)
    totals = Counter()
    for entry in plan:
        totals.update({k:entry[k] for k in (*schedule_walk.COUNTERS,*schedule_walk.DETAIL,
                                             'caster_visits','body_dispatches','body_draws') if k in entry})
    whole = report['whole']
    paired = whole['paired']
    rear = report['back_projection']
    # These are overlapping rejection reasons. An unmeasured visible display
    # cannot count as a successful comparison with zero differing pixels.
    problems = dict(
        timing_displays=sum(e['mode']=='timing' for e in plan),
        missing_visibility=observed['missing'],
        unpaired_visible_displays=observed['visible_displays']-paired['paired_displays'],
        unpaired_opaque_pixels=whole['pixels']['opaque']-paired['paired_pixels'],
        no_complete_visible_comparison=int(not whole['without_skips']['paired_pixels']),
        no_moving_comparison=int(not whole['moving_without_skips']['paired_pixels']),
        no_rear_comparison=int(not rear['without_skips']['paired_pixels']),
        stale_tiles=totals['stale'],time_drops=totals['by_time'],count_drops=totals['by_count'],
        rollbacks=totals['rollbacks'],skipped_lamps=report['measurement']['skipped_lamps'],
        invalid_faces=observed['visible_invalid_faces'],
        incomplete_groups=observed['incomplete_visible_groups'],
        caster_count_mismatch=sum(e['caster_visits']!=e['draws'] for e in plan if e['mode']=='measure'),
        visible_without_update=observed['visible_without_update'],
        visible_without_candidates=observed['visible_without_candidates'],
        unselected_faces=observed['visible_unselected_faces'],
        omitted_eligible_faces=observed['visible_omitted_faces'],
        above_threshold_pixels=paired['brighter']+paired['darker'])
    issues = {k:v for k,v in problems.items() if v}
    report.update(verified=not issues,issues=issues,coverage=observed,exhaustive_totals=dict(totals))
    report['limits'].extend([
        'The pass criterion applies to paired opaque receivers, including those beneath alpha. '
        'Unequal half-precision sums are retained separately. Differences strictly above 0.01 fail.',
        'Empty startup displays can have invalid requests. A missing record has unknown visibility '
        'and prevents verification, including at the first or last display.',
        'Per-region and 30-second paired statistics use displays with an update. Coverage also '
        'counts visible records without updates, even when the viewer repeats its last frame. '
        'A repeated frame number and viewport cannot establish a second lighting comparison.',
        'Caster visits count selected face allowlists. Body dispatches count eligible opaque shadow '
        'passes. Body draws count nonempty joint mesh calls. Control avatars can have no system body '
        'and an alpha mask can hide it. Neither counter establishes which surface received light.',
        'This diagnostic measures correctness during dense replay. It does not qualify performance.'])
    return report


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--output',type=Path)
    args = parser.parse_args()
    result = analyse(args.folder)
    text = json.dumps(result,indent=2,allow_nan=False)+'\n'
    if args.output:
        args.output.write_text(text,encoding='utf-8',newline='\n')
    else:
        print(text,end='')
    if not result['verified']:
        raise SystemExit('Exhaustive walk failed. '+', '.join(result['issues']))
