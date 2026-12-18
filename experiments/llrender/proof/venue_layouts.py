# SPDX-License-Identifier: GPL-3.0-or-later
"""Audit anonymous shadow submissions against the producer and unoffset cube selector."""
import argparse
from collections import Counter
from functools import lru_cache
from itertools import combinations
import json
import math
from pathlib import Path

from light_layouts import layouts, OPPOSITE
from replay import require, sha
from tilt import trace

TARGET = Path(__file__).resolve().parents[1]/'evidence'/'venue-layouts.json'
GUARD = 16  # llprojectorshadowpool.h kCellGuard per edge
FACES = ('-Z','+X','-X','+Y','-Y','+Z')
KINDS = ('narrow_projector','wide_projector','point')


def quarter(x,y):
    # Solid angle of [0,x] x [0,y] on the unit-distance projection plane.
    return math.atan2(x*y,math.hypot(1.,x,y))


def side(x,y):
    """Solid angle of one side where x > 1 and x >= abs(y)."""
    if x<=1:
        return 0.
    # Between 1 and min(x,y) the diagonal splits a square annulus in half.
    # Beyond y the entire rectangular tail belongs to the X face.
    diagonal = min(x,y)
    wedge = quarter(diagonal,diagonal)-quarter(1,1) if diagonal>1 else 0.
    tail = max(y,1)
    return wedge + (2*(quarter(x,y)-quarter(tail,y)) if x>tail else 0.)


def projector(x,y):
    # LLProjectorShadows::spot_grid and cube_face_needed use distinct thresholds.
    if max(x,y)<=1.05:
        return KINDS[0],{0:1.}
    omega = {0:4*quarter(min(x,1),min(y,1))}
    if x>1:
        omega[1] = omega[2] = side(x,y)
    if y>1:
        omega[3] = omega[4] = side(y,x)
    area = 4*quarter(x,y)
    require(area>0 and math.isclose(sum(omega.values()),area,rel_tol=1.e-11),
            'beam partition does not close')
    return KINDS[1],{i:v/area for i,v in omega.items()}


@lru_cache(maxsize=4096)
def geometry(point,fov,aspect):
    if point:
        return KINDS[2],{i:1/6 for i in range(6)}
    y = math.tan(.5*fov)
    return projector(y*aspect,y)


def adjacent(faces):
    return [(a,b) for a,b in combinations(faces,2) if OPPOSITE[a]!=b]


def ratio(a,b):
    # cellInterior in llprojectorshadowpool.h and ct.w in sampleProjectorCubeShadowRGB.
    return (max(a,b)-2*GUARD)/(min(a,b)-2*GUARD)


class Group:
    def __init__(self):
        self.n = Counter()
        self.distinct = set()
        self.partial_keys = set()
        self.mixed_keys = set()
        self.changed_keys = set()
        self.missing = Counter()
        self.required = Counter()
        self.widths = Counter()
        self.skew = Counter()
        self.solid = 0.
        self.worst = 0.
        self.longest = 0

    def observe(self,key,expected,sizes):
        n = self.n
        self.distinct.add(key)
        n['submissions'] += 1
        n['expected_faces'] += len(expected)
        n['submitted_faces'] += len(sizes)
        self.widths.update(sizes.values())
        self.required.update(expected.keys())
        absent = expected.keys()-sizes.keys()
        n['extra_faces'] += len(sizes.keys()-expected.keys())
        if absent:
            self.missing.update(absent)
            self.partial_keys.add(key)
            n['partial'] += 1
            fraction = sum(expected[i] for i in sorted(absent))
            self.solid += fraction
            self.worst = max(self.worst,fraction)
            n['partial_missing_at_least_half_beam'] += int(fraction>=.5-1.e-12)
        edges = adjacent(sizes)
        n['adjacent_pairs'] += len(edges)
        n['with_adjacency'] += bool(edges)
        mixed = False
        for a,b in edges:
            u,v = sorted((sizes[a],sizes[b]))
            if u!=v:
                self.skew[u,v] += 1
                mixed = True
        if mixed:
            self.mixed_keys.add(key)
        n['mixed'] += mixed
        n['partial_and_mixed'] += bool(absent and mixed)
        return bool(absent),mixed

    def transition(self,key,sizes,last,prior):
        n = self.n
        n['continuous'] += 1
        lost = last.keys()-sizes.keys()
        added = sizes.keys()-last.keys()
        n['losing_faces'] += bool(lost)
        n['gaining_faces'] += bool(added)
        n['lost_faces'] += len(lost)
        n['gained_faces'] += len(added)
        shared = sizes.keys() & last.keys()
        n['shared_faces'] += len(shared)
        changed = False
        for face in shared:
            a,b = last[face],sizes[face]
            if a!=b:
                changed = True
                n['increases' if a<b else 'decreases'] += 1
                n['immediate_reversals'] += int(prior.get(face)==b)
        if changed:
            self.changed_keys.add(key)
        n['size_changes'] += changed
        return changed

    def report(self):
        n = self.n
        require(n['expected_faces']+n['extra_faces']==n['submitted_faces']+sum(self.missing.values()),
                'face accounting')
        return dict(
            distinct_keys=len(self.distinct),lamp_displays=n['submissions'],
            expected_faces=n['expected_faces'],submitted_faces=n['submitted_faces'],
            tile_sizes={str(k):v for k,v in sorted(self.widths.items())},
            unexpected_faces=n['extra_faces'],missing_faces=sum(self.missing.values()),
            missing_by_face={FACES[i]:dict(missing=self.missing[i],expected=self.required[i])
                             for i in sorted(self.required)},
            partial_keys=len(self.partial_keys),partial_lamp_displays=n['partial'],
            longest_contiguous_partial_displays=self.longest,
            partial_missing_at_least_half_beam=n['partial_missing_at_least_half_beam'],
            mean_missing_percent_when_partial=round(100*self.solid/n['partial'],5) if n['partial'] else None,
            worst_missing_percent=round(100*self.worst,5),
            keys_with_unequal_neighbors=len(self.mixed_keys),
            lamp_displays_with_adjacent_pairs=n['with_adjacency'],
            lamp_displays_with_unequal_neighbors=n['mixed'],
            partial_and_unequal=n['partial_and_mixed'],
            adjacent_pairs=n['adjacent_pairs'],equal_pairs=n['adjacent_pairs']-sum(self.skew.values()),
            unequal_pairs=sum(self.skew.values()),
            unequal_pair_sizes=[dict(tiles=[a,b],interiors=[a-2*GUARD,b-2*GUARD],
                                     interior_ratio=round(ratio(a,b),5),pairs=count)
                                 for (a,b),count in sorted(self.skew.items())],
            transitions=dict(
                consecutive_same_projection=n['continuous'],gaining_faces=n['gaining_faces'],
                losing_faces=n['losing_faces'],gained_faces=n['gained_faces'],lost_faces=n['lost_faces'],
                complete_to_partial=n['complete_to_partial'],partial_to_complete=n['partial_to_complete'],
                shared_faces=n['shared_faces'],keys_with_size_change=len(self.changed_keys),
                lamp_size_changes=n['size_changes'],face_size_changes=n['increases']+n['decreases'],
                increases=n['increases'],decreases=n['decreases'],immediate_face_reversals=n['immediate_reversals']))


def audit(stream):
    groups = {name:Group() for name in KINDS}
    previous,prior,runs = {},{},{}
    totals = Counter()
    for display,_,_,lamps in stream:
        totals['displays'] += 1
        require(display==totals['displays'],'nonconsecutive displays')
        totals['empty'] += not lamps
        partial = mixed = resizing = loss = False
        next_runs = {}
        for key,(fov,aspect,sizes) in lamps.items():
            require(min(sizes.values())>=64,'below producer tile floor')
            kind,expected = geometry(key[0],fov,aspect)
            g = groups[kind]
            absent,unequal = g.observe(key,expected,sizes)
            partial |= absent
            mixed |= unequal
            last = previous.get(key)
            same = last is not None and last[:2]==(fov,aspect)
            if absent:
                run = runs.get(key,0)+1 if same else 1
                next_runs[key] = run
                g.longest = max(run,g.longest)
            if not same:
                totals['projection_changes'] += int(last is not None)
                continue
            old = prior.get(key)
            before = old[2] if old and old[:2]==(fov,aspect) else {}
            resizing |= g.transition(key,sizes,last[2],before)
            was_partial = bool(expected.keys()-last[2].keys())
            g.n['complete_to_partial'] += absent and not was_partial
            g.n['partial_to_complete'] += was_partial and not absent
            loss |= bool(last[2].keys()-sizes.keys())
        totals['partial'] += partial
        totals['mixed'] += mixed
        totals['partial_and_mixed'] += partial and mixed
        totals['face_loss'] += loss
        totals['resizing'] += resizing
        prior,previous,runs = previous,lamps,next_runs
    return dict(displays=dict(totals),groups={name:g.report() for name,g in groups.items()})


def measure(folder):
    angles = (folder/'packets'/'angles.bin').read_bytes()
    data = (folder/'packets'/'layouts.bin').read_bytes()
    frames = list(trace(angles))
    result = audit(layouts(data,frames))
    groups = result['groups']
    raw = sum(f['point_tiles']+f['spot_tiles'] for f in frames)
    unique = sum(g['submitted_faces'] for g in groups.values())
    require(unique<=raw,'more faces than records')
    return dict(spdx='GPL-3.0-or-later',angles_sha256=sha(angles),layouts_sha256=sha(data),
                raw_face_records=raw,duplicate_face_records=raw-unique,
                displays_using_pool=sum(f['local_mode']=='pool' for f in frames),
                cube_guard_per_edge=GUARD,**result,
                method=[
                    'Join M1LT and M1VT by display, clocks and both family counts. Count each submitted lamp face once per display.',
                    'Replay spot_grid and cube_face_needed from submitted FOV and aspect. A projector stays single-tile '
                    'through max tangent 1.05. Beyond that, include central -Z and both sides of each axis with tangent >1. '
                    'Points require six faces. Opposite faces share no edge.',
                    'The beam percentage integrates ideal unoffset stCubeFacePick directions in solid angle. '
                    'Normalize per lamp before averaging over partial submissions. Each point face spans one sixth.',
                    'Only consecutive displays with the same runtime key, family, FOV and aspect contribute transitions. '
                    'Each shared face with a different size counts once. An immediate reversal is A to B to A on three '
                    'consecutive displays. A lamp size change counts once regardless of how many of its faces changed.'
                ],
                limits=[
                    'No layout record exists for a lamp submitting zero tiles. Counts describe submitted shadow lookups only. '
                    'Runtime keys can change on re-entry. Identical projection parameters do not imply a static pose.',
                    'setupLight requires placed, valid, drawn faces compatible with the reference pose. The trace cannot '
                    'distinguish unfilled, unplaced or pose-incompatible faces. An absent cell yields unit visibility in '
                    'sampleProjectorCubeShadowRGB. A missing side is not necessarily sampled.',
                    'Interior ratios compare linear texel spacing at a shared edge. Angular coverage excludes near/far '
                    'clipping, normal offsets, cookies, blockers, materials, screen coverage and light power. '
                    'No image error, light loss or cause of a visible artifact is inferred.'
                ])


def checks():
    require(set(projector(1.05,1.05)[1])=={0},'single tile threshold')
    require(set(projector(1.,2.)[1])=={0,3,4},'strict side threshold')
    require(set(projector(2.,.5)[1])=={0,1,2},'asymmetric beam')
    require(set(projector(1.01,2.)[1])==set(range(5)),'both sides of wide beam')
    omega = projector(2,2)[1]
    require(math.isclose(omega[0],(2*math.pi/3)/(4*quarter(2,2))) and
            len(set(omega[i] for i in range(1,5)))==1,'square beam')
    require(len(adjacent(range(6)))==12 and not adjacent([1,2]) and ratio(64,512)==15,
            'adjacency and guard correction')
    key = (True,1)
    full = {i:64 for i in range(6)}
    partial = {0:128,1:64,2:64}
    lamp = lambda faces: {key:(0.,1.,faces)}
    sequence = [lamp(full),lamp(partial),lamp(full),{},lamp(partial)]
    result = audit((i,0,0,row) for i,row in enumerate(sequence,1))['groups']['point']
    t = result['transitions']
    require(result['missing_faces']==6 and result['unequal_pairs']==4 and
            result['mean_missing_percent_when_partial']==50 and t['lost_faces']==3 and
            t['lamp_size_changes']==2 and t['immediate_face_reversals']==1,'gap and reversal accounting')


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    checks()
    report = measure(args.folder)
    if args.record:
        TARGET.write_text(json.dumps(report,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    require(report==json.loads(TARGET.read_bytes()),'layout evidence mismatch')
    print(report['displays'])
