# SPDX-License-Identifier: GPL-3.0-or-later
"""Count sustained low-resolution point shadows in three single-region walks."""
import argparse
from collections import Counter
import json
from pathlib import Path

from light_layouts import layouts
from replay import require, sha
from tilt import trace
from venue_layouts import GUARD, TARGET as LAYOUTS

TARGET = LAYOUTS.with_name('point-density.json')
WALKS = ('whole-avatar', 'schedule-walk', 'complete-walk')
FLOOR = 64


def interior(size):
    return size - 2*GUARD


def survey(stream):
    faces, uniform, changes, n = Counter(), Counter(), Counter(), Counter()
    previous, starts = {}, {}
    longest = (0., 0)
    for display, _, clock, lamps in stream:
        n['displays'] += 1
        require(display == n['displays'], 'display gap')
        current, runs = {}, {}
        for (point, key), (fov, aspect, sizes) in lamps.items():
            if not point:
                continue
            require(sizes and min(sizes.values()) >= FLOOR and set(sizes) <= set(range(6)),
                    'unexpected point face')
            faces.update(sizes.values())
            n['lamp_displays'] += 1
            projection = (fov, aspect)
            current[key] = (projection, sizes)
            last = previous.get(key)
            paired = last is not None and last[0] == projection
            if paired:
                n['paired_lamps'] += 1
                old = last[1]
                shared = sizes.keys() & old.keys()
                n['paired_faces'] += len(shared)
                delta = [(old[i], sizes[i]) for i in shared if old[i] != sizes[i]]
                changes.update(delta)
                n['resized_lamps'] += bool(delta)
            if len(sizes) != 6:
                n['partial'] += 1
            elif len(set(sizes.values())) != 1:
                n['full_mixed'] += 1
                n['full_mixed_with_floor'] += FLOOR in sizes.values()
            else:
                width = sizes[0]
                uniform[width] += 1
                if width == FLOOR:
                    first = starts.get(key) if paired else None
                    if first is None:
                        n['runs'] += 1
                        first = (display, clock)
                    runs[key] = first
                    longest = max(longest, (clock-first[1], display-first[0]+1))
                    n['after_5s'] += clock-first[1] >= 5000
        n['with_points'] += bool(current)
        n['with_floor'] += bool(runs)
        previous, starts = current, runs
    require(n['lamp_displays'] == n['partial'] + n['full_mixed'] + uniform.total(),
            'lamp accounting')
    return dict(displays=n['displays'], displays_with_points=n['with_points'],
                lamp_displays=n['lamp_displays'], submitted_faces=faces.total(),
                missing_faces=6*n['lamp_displays']-faces.total(),
                partial=n['partial'], full_mixed=n['full_mixed'],
                full_mixed_with_floor=n['full_mixed_with_floor'],
                widths=[dict(tile=w, interior=interior(w), faces=count, full_uniform=uniform[w],
                             pitch_at_4m_mm=round(8000/interior(w), 3))
                        for w, count in sorted(faces.items())],
                all_six_at_floor=dict(displays=n['with_floor'], lamp_displays=uniform[FLOOR],
                                      runs=n['runs'], lamp_displays_at_least_5s_into_run=n['after_5s'],
                                      longest_ms=round(longest[0], 3), longest_displays=longest[1]),
                paired_lamps=n['paired_lamps'], resized_lamps=n['resized_lamps'],
                paired_faces=n['paired_faces'], resized_faces=changes.total(),
                changes=[dict(before=a, after=b, pitch_multiplier=round(interior(a)/interior(b), 5),
                              faces=count) for (a, b), count in sorted(changes.items())])


def measure(name, folder):
    src = json.loads(TARGET.with_name(name+'.json').read_bytes())
    angles = (folder/'packets/angles.bin').read_bytes()
    tiles = (folder/'packets/layouts.bin').read_bytes()
    ref = src['back_projection']['triplets']['residual_check'] if name == 'whole-avatar' else src
    require(sha(angles) == src['angles_sha256'] and sha(tiles) == ref['layouts_sha256'],
            'wrong capture for '+name)
    frames = list(trace(angles))
    result = survey(layouts(tiles, frames))
    require(result['displays'] == src['main_displays'] and
            result['submitted_faces'] == sum(f['point_tiles'] for f in frames),
            'point totals disagree with main trace')
    if name == 'complete-walk':
        point = json.loads(LAYOUTS.read_bytes())['groups']['point']
        require(all(point[k] == result[k] for k in ('lamp_displays', 'submitted_faces', 'missing_faces'))
                and point['transitions']['face_size_changes'] == result['resized_faces']
                and point['tile_sizes'] == {str(w['tile']): w['faces'] for w in result['widths']},
                'different point counts from venue audit')
    return dict(angles_sha256=src['angles_sha256'], layouts_sha256=ref['layouts_sha256'], **result)


def checks():
    full = dict.fromkeys(range(6), FLOOR)
    mixed = {**full, 1:256}
    sequence = [full, full, mixed, full, {}, full, {1:64}, full]
    spot = {(False, 1): (1., 1., full)}
    stream = ((i, 0, i*5000, {**spot, (True, 1):(0., 1., s)} if s else spot)
              for i, s in enumerate(sequence, 1))
    r = survey(stream)
    require(r['all_six_at_floor'] == dict(displays=5, lamp_displays=5, runs=4,
                                         lamp_displays_at_least_5s_into_run=1,
                                         longest_ms=5000, longest_displays=2)
            and r['full_mixed'] == 1 and r['missing_faces'] == 5 and r['resized_faces'] == 2
            and r['changes'][1]['pitch_multiplier'] == 7., 'point run or transition accounting')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for walk in WALKS:
        parser.add_argument(walk, type=Path)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    checks()
    walks = {k: measure(k, vars(args)[k]) for k in WALKS}
    report = dict(spdx='GPL-3.0-or-later', guard_per_side=GUARD, tile_floor=FLOOR, walks=walks,
                  method=[
                      'Each submitted point light counts once per display. Partial, full mixed and full uniform at each tile width partition these observations. Projectors are excluded.',
                      'Runs require the same runtime key and projection at the floor on all six faces on every consecutive display. Time spans the first and last display starts. Longest is by elapsed time.',
                      'Changes compare shared faces of consecutive submissions for the same key and projection. Pitch is 2 times axial distance divided by interior width on a plane parallel to a cube face.',
                  ], limits=[
                      'No zero-face lamps, visible receiver counts, light power, filter results or correspondence with video frames. Runtime keys are local to each walk.',
                      'Widths describe submitted lookup rectangles. A resized rectangle may still contain nearest-copied data until redrawn. The layouts do not establish native detail or freshness.',
                      'Four metres is illustrative. Pitch measures sampling density, not error or the final width of an edge. A run can include camera and object motion and long intervals between displays.',
                  ])
    if args.record:
        TARGET.write_text(json.dumps(report, indent=2, allow_nan=False)+'\n', encoding='utf-8', newline='\n')
    require(report == json.loads(TARGET.read_bytes()), 'point density evidence mismatch')
    for name, row in walks.items():
        print(name, row['all_six_at_floor'])
