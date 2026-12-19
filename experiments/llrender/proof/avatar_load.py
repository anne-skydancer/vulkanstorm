# SPDX-License-Identifier: GPL-3.0-or-later
"""Separate measured face allowlists and workload from point-caster overlap estimates."""
import argparse
from collections import Counter
import csv
import hashlib
import json
from pathlib import Path
import struct

import numpy as np

from complete_walk import ledger
from light_layouts import layouts
from replay import require, sha
from schedule_demand import census, EVIDENCE, PAD, TICKS
from tilt import trace
from venue_layouts import GUARD

TARGET = EVIDENCE/'avatar-load.json'


def quantiles(values):
    return np.percentile(values, [0, 50, 95, 100]).round(5).tolist()


def exhaustive(packets):
    ref = json.loads((EVIDENCE/'complete-walk.json').read_bytes())
    raw = (packets/'schedule.csv').read_bytes()
    require(sha(raw) == ref['schedule_sha256'], 'wrong exhaustive walk')
    plan = ledger(raw)
    totals = ref['exhaustive_totals']
    require(len(plan) == ref['main_displays'] and all(sum(r[k] for r in plan) == v
            for k, v in totals.items()), 'schedule drift')
    active = [r for r in plan if r['mode'] == 'measure']
    require(all(r['lamps'] == r['groups'] > 0 and r['selected'] == r['faces'] > 0 and
                r['draws'] == r['caster_visits'] >= r['faces'] for r in active), 'partial schedule')
    visits, faces, lamps = (np.array([r[k] for r in active]) for k in ('caster_visits', 'faces', 'lamps'))
    # Each caster appears at most once on each of at most six faces per lamp.
    # Every active lamp has at least one such pair. The pigeonhole bound
    # counts (caster, lamp, display) tuples, never distinct residents.
    minimum = np.maximum(lamps, (visits+5)//6)
    return dict(schedule_sha256=sha(raw), displays=len(plan), updates=len(active),
                totals={k:totals[k] for k in ('groups', 'faces', 'caster_visits', 'body_dispatches', 'body_draws')},
                per_update={k:quantiles([r[k] for r in active]) for k in
                            ('groups', 'faces', 'caster_visits', 'body_dispatches', 'body_draws')},
                visits_per_face=round(float(visits.sum()/faces.sum()), 5),
                visits_per_lamp=round(float(visits.sum()/lamps.sum()), 5),
                update_mean_visits_per_face=quantiles(visits/faces),
                update_mean_visits_per_lamp=quantiles(visits/lamps),
                minimum_caster_lamp_display_tuples=int(minimum.sum()),
                minimum_tuples_per_lamp=round(float(minimum.sum()/lamps.sum()), 5),
                guaranteed_updates_with_at_least_one_face_at_or_above={
                    str(k):int((visits > (k-1)*faces).sum()) for k in (2, 3, 5, 6, 8, 10)})


def selected(packets):
    ref = json.loads((EVIDENCE/'room-lighting.json').read_bytes())['input_sha256']
    raw = {name:(packets/name).read_bytes() for name in ref}
    require({k:sha(v) for k,v in raw.items()} == ref, 'wrong selected-face recording')
    frames = list(trace(raw['angles.bin']))
    # This capture entered the venue mid-run. Anchor the cut at census 14,
    # the first sample more than eight seconds after arrival completed.
    first = next(i+1 for i,r in enumerate(frames) if r['sample'] == 14)
    by_display = {}
    for r in csv.DictReader(raw['avatar.csv'].decode('ascii').splitlines()):
        d = int(r['display'])
        if d >= first and int(r['lamp']):
            by_display.setdefault(d, []).append(r)
    counts = {}
    for display, _, _, lamps in layouts(raw['layouts.bin'], frames):
        used = set()
        for r in by_display.get(display, []):
            point, key = r['point'] == '1', int(r['lamp'])
            count = int(r['current'])
            require(key not in used and r['consumed'] == r['measured'] == '1' and
                    lamps[point, key][2][int(r['face'])] == int(r['size']) and 1 <= count <= 24,
                    'unpaired selected face')
            used.add(key)
            kind = 'point' if point else 'projector'
            counts.setdefault(kind+'_probe', []).append((display, count))
            if int(r['age']) == 0:
                require(count == int(r['previous']), 'fresh allowlist disagrees')
                counts.setdefault(kind+'_live', []).append((display, count))
    summary = {}
    for key, pairs in counts.items():
        hist = Counter(n for _, n in pairs)
        summary[key] = dict(displays=len({d for d,_ in pairs}), faces=len(pairs),
                            visits=sum(n for _,n in pairs), multiple=len(pairs)-hist[1],
                            displays_with_multiple=len({d for d,n in pairs if n > 1}),
                            mean_per_face=round(sum(n for _,n in pairs)/len(pairs), 5),
                            caster_histogram={str(n):v for n,v in sorted(hist.items())})
    comparison = compare_probes(packets, raw['angles.bin'], frames, by_display)
    return dict(inputs=ref, first_display=first, last_display=len(frames),
                point_comparison=comparison, **summary)


def intersections(avatars, points, pad, tangent):
    """World-aligned point frusta. At the furthest reachable axial distance,
    each of the other two box intervals must overlap the cross-section.
    """
    boxes = np.array([bounds for _, bounds in avatars.values()])
    centers = np.array([pose[:3] for _, _, pose, _ in points])[:, None, :]
    far = np.array([1.5*params[6] for _, _, _, params in points])[:, None]
    lo, hi = boxes[:, :3]-centers-pad, boxes[:, 3:]-centers+pad
    distance = np.maximum(lo, -hi)
    masks = []
    for axis, sign in ((2,-1), (0,1), (0,-1), (1,1), (1,-1), (2,1)):
        near_box, far_box = (lo, hi) if sign > 0 else (-hi, -lo)
        stop = np.minimum(far, far_box[..., axis])
        cross = np.maximum(distance[..., (axis+1)%3], distance[..., (axis+2)%3])
        masks.append((stop >= np.maximum(.05, near_box[..., axis])) & (cross <= tangent*stop))
    return np.stack(masks, axis=1)


def exposure(data):
    return dict(count=int(data.size), total=int(data.sum()), empty=int((data == 0).sum()),
                multiple=int((data >= 2).sum()), distribution=quantiles(data))


def compare_probes(packets, angles, frames, by_display):
    """Test count compatibility without assuming lamp keys match object slots."""
    chain = hashlib.sha256()
    totals = Counter()
    for d, rows in by_display.items():
        tick = frames[d-1]['sample']
        probes = [r for r in rows if r['point'] == '1']
        if not tick or not probes:
            continue
        eye = struct.unpack_from('<3f', angles, 12+(d-1)*944+56)
        avatars, lights, digest = census(packets.parent, tick, eye)
        chain.update(bytes.fromhex(digest))
        points = [v for v in lights if not v[1]]
        follow = [i for i,(dist,_) in enumerate(avatars.values()) if 2.4 < dist < 2.5]
        require(len(follow) == 1, 'ambiguous follow proxy')
        # A joint hit requires the core frustum to touch the unpadded box,
        # assuming that box actually contains the selected joint. Probe range
        # is measured to the chest, which can differ from the selected joint.
        index = follow[0]
        box = list(avatars.values())[index][1]
        lamps = np.array([pose[:3] for _, _, pose, _ in points])
        lo, hi = box[:3]-lamps, box[3:]-lamps
        minimum = np.linalg.norm(np.maximum(0, np.maximum(lo, -hi)), axis=1)
        maximum = np.linalg.norm(np.maximum(-lo, hi), axis=1)
        core = intersections(avatars, points, 0., 1.)[:, :, index]
        totals['samples'] += 1
        for r in probes:
            face, width = int(r['face']), int(r['size'])
            distance, observed = float(r['range_m']), int(r['current'])
            possible = core[:, face] & (minimum <= distance+.001) & (maximum >= distance-.001)
            mask = intersections(avatars, points, PAD, width/(width-2*GUARD))
            counts = mask[possible, face].sum(axis=1)
            totals['probes'] += 1
            totals['age_zero'] += int(r['age']) == 0
            totals['multiple_candidate_lamps'] += len(counts) > 1
            totals['any_match'] += observed in counts
            totals['unanimous_match'] += bool(len(counts) and np.all(counts == observed))
    require(totals['samples'] and totals['probes'], 'no matching census displays')
    return dict(census_digest_chain_sha256=chain.hexdigest(), **totals)


def estimate(packets):
    ref = json.loads((EVIDENCE/'schedule-demand.json').read_bytes())
    angles = (packets/'angles.bin').read_bytes()
    require(sha(angles) == ref['angles_sha256'], 'wrong census walk')
    frames = list(trace(angles))
    layout = (packets/'layouts.bin').read_bytes()
    require(sha(layout) == json.loads((EVIDENCE/'point-density.json').read_bytes())
            ['walks']['whole-avatar']['layouts_sha256'], 'wrong layout walk')
    chain = hashlib.sha256()
    rows, models = [], {}
    for display, _, _, lamps in layouts(layout, frames):
        tick = frames[display-1]['sample']
        if tick not in TICKS:
            continue
        eye = struct.unpack_from('<3f', angles, 12+(display-1)*944+56)
        avatars, lights, digest = census(packets.parent, tick, eye)
        chain.update(bytes.fromhex(digest))
        points = [v for v in lights if not v[1]]
        submitted = [sizes for (p,_), (_,_,sizes) in lamps.items() if p]
        rows.append(dict(tick=tick, display=display, known_noncontrol_avatars=len(avatars),
                         model_points=len(points), submitted_points=len(submitted),
                         submitted_point_faces=sum(map(len, submitted))))
        previous = None
        for pad, width in ((0., 0), (PAD, 0), (PAD, 256), (PAD, 128), (PAD, 64)):
            tangent = width/(width-2*GUARD) if width else 1.
            mask = intersections(avatars, points, pad, tangent)
            require(previous is None or np.all(~previous | mask), 'nonmonotonic guards')
            previous = mask
            models.setdefault((pad, width), []).append(mask)
    require([r['tick'] for r in rows] == list(TICKS) and
            chain.hexdigest() == ref['census_digest_chain_sha256'], 'census drift')
    scenarios = []
    for (pad, width), masks in models.items():
        faces = np.concatenate([m.sum(axis=2).ravel() for m in masks])
        lamps = np.concatenate([m.any(axis=1).sum(axis=1) for m in masks])
        scenarios.append(dict(padding_m=pad, guarded_tile=width or None,
                              distinct_boxes_per_lamp=exposure(lamps), boxes_per_face=exposure(faces),
                              total_face_visits_by_sample=[int(m.sum()) for m in masks]))
    return dict(census_digest_chain_sha256=chain.hexdigest(), layouts_sha256=sha(layout),
                model_points=sum(r['model_points'] for r in rows),
                submitted_points=sum(r['submitted_points'] for r in rows),
                samples=rows, scenarios=scenarios)


def checks():
    # Origin spans all faces. A diagonal caster appears on two, and a
    # narrower projection of a third box needs the guard on +X.
    boxes = {0:(0., (-1,-1,-1,1,1,1)), 1:(0., (1.,1.,0.,1.,1.,0.)),
             2:(0., (1.,1.5,0.,1.,1.5,0.)), 3:(0., (4.,0.,0.,4.,0.,0.))}
    points = [(None, False, (0.,0.,0.), (0,)*6+(2.,))]
    main = intersections(boxes, points, 0., 1.)[0]
    wide = intersections(boxes, points, 0., 2.)[0]
    require(main.sum(0).tolist() == [6, 2, 1, 0] and not main[1, 2] and wide[1, 2],
            'point cube intersection')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('room', 'whole', 'complete'):
        parser.add_argument(name, type=Path)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    checks()
    result = dict(spdx='GPL-3.0-or-later', distribution='minimum, median, p95, maximum',
                  exhaustive=exhaustive(args.complete/'packets'), selected=selected(args.room/'packets'),
                  point_model=estimate(args.whole/'packets'),
                  limits=[
                      'Three separate sessions. A visit admits an avatar to a face allowlist. It does not imply a body draw, new shadow pixels, or a distinct resident. Control avatars can be admitted.',
                      'Exhaustive counters cover all active lamp groups including projectors. They preserve sums per update, not individual lamp or face counts. One caster can visit at most six faces of one lamp per display.',
                      'Selected faces are a historical diagnostic, at most ten lamps per display and one self-overlapping face per lamp. Probe counts are private same-pose allowlists. Live is their age-zero subset with matching actual counts. Both had a 24-caster cap.',
                      'Point comparison uses every selected point probe coinciding with a census. Assume the unique avatar at 2.4 to 2.5 m from the eye contains the selected joint and chest in its recorded box. Keep possible core-face and chest-range matches within 1 mm, then test padded counts using measured widths. Agreement is compatibility, not lamp identification or independent validation of crowd counts.',
                      'The model uses known non-control avatar boxes and up to sixteen nearby eligible points per census. Test six world-aligned face volumes separately, far clip 1.5 times radius and near 5 cm. Null tile means no guard. Otherwise use 16 texels per edge.',
                      'The model includes empty faces. It lacks appearance eligibility, held lamp history, actual per-lamp widths, occlusion and material coverage. Census keys cannot identify runtime lamp keys. Submitted counts check population only. No extrapolation to unsampled displays.'
                  ])
    if args.record:
        TARGET.write_text(json.dumps(result, indent=2, allow_nan=False)+'\n', encoding='utf-8', newline='\n')
    require(result == json.loads(TARGET.read_bytes()), 'load evidence drift')
    print(result['exhaustive'])
