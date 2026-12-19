# SPDX-License-Identifier: GPL-3.0-or-later
"""Anonymous M1SP/M1VT replay of point membership and independent 512-interior storage."""
import argparse
from collections import Counter
from dataclasses import dataclass
import hashlib
import json
import math
from pathlib import Path
import struct

from light_layouts import layouts
from replay import AVATAR, ATTACHED, HUD, PROJECTOR, UNKNOWN, decode, require, sha
from room import Camera
from schedule_demand import PAD, axes, overlaps
from tilt import trace

TARGET = Path(__file__).resolve().parents[1]/'evidence'/'virtual-replay.json'
REACH, DROP = 128., 140.8
CORE, GUARD, SIDE = 512, 16, 8192
CELL = CORE+2*GUARD
KINDS = ('point', 'wide', 'narrow')


@dataclass(frozen=True)
class Lamp:
    key: tuple
    nearby: bool
    position: tuple
    radius: float
    # Spot parameters only. A point has no frustum fields.
    spot: tuple = ()


@dataclass
class Sample:
    eye: tuple
    origin: tuple
    lamps: list
    bounds: list
    unknown: int
    eligible: Counter
    digest: str


def sample(path):
    data = {}
    scene = decode(path.read_bytes(), details=data)
    if not scene.world:
        return None
    camera = Camera.main(scene)
    require(camera is not None and camera.far == REACH, 'unexpected camera reach')
    lamps, bounds, unknown, eligible = [], [], 0, Counter()
    for slot, entity in scene.items.items():
        if entity.flags & AVATAR:
            if entity.flags & UNKNOWN:
                unknown += 1
            else:
                lo, hi = entity.box[:3], entity.box[3:]
                bounds.append((tuple((a+b)*.5 for a,b in zip(lo,hi)),
                               tuple((b-a)*.5+PAD for a,b in zip(lo,hi))))
        if not entity.lights:
            continue
        spot = bool(entity.flags & PROJECTOR)
        eligible['projectors' if spot else 'points'] += 1
        pose, light = data[slot][:2]
        if entity.flags & (ATTACHED|HUD) or entity.parent[0] or min(pose[7:]) <= 0:
            continue
        # Pool-specific gates are stricter than the packet's Eligible bit.
        power = sum(v*v for v in light[:3])
        if spot:
            if power < .001 or not 0 < light[3] < 3.1:
                continue
        elif power < .02 or light[6] < 2.5:
            continue
        lamps.append(Lamp(entity.key, bool(entity.selected), pose[:3], light[6],
                          (pose[3:7], pose[7:], light[3]) if spot else ()))
    return Sample(tuple(camera.eye), scene.origin, lamps, bounds, unknown, eligible, scene.digest)


def point_sets(lamps, eye, old, new):
    # Old policy counts each of the 16 nearby picks before testing reach.
    # It reconsiders held point records only when fewer than 16 were picked.
    candidates = [(math.dist(eye,l.position), l.key, l) for l in lamps if not l.spot]
    ranks = sorted((d,key) for d,key,l in candidates if l.nearby)
    cut = {key for _,key in ranks[:16]}
    if len(cut) < 16:
        cut |= old
    legacy, proposed, required = set(), set(), set()
    expanded_only, outside_nearby = set(), set()
    for distance, key, lamp in candidates:
        original = distance-lamp.radius
        expanded = distance-1.5*lamp.radius
        if key in cut and original <= (DROP if key in old else REACH):
            legacy.add(key)
        if (lamp.nearby or key in new) and expanded <= (DROP if key in new else REACH):
            proposed.add(key)
        if expanded <= REACH:
            if lamp.nearby or key in new:
                required.add(key)
            if original > REACH:
                expanded_only.add(key)
            if not lamp.nearby:
                outside_nearby.add(key)
    require(required <= proposed and legacy <= proposed, 'lost an eligible point')
    tied = len(ranks) > 16 and ranks[15][0] == ranks[16][0]
    return legacy, proposed, required, expanded_only, outside_nearby, tied


def replay(points):
    stats = {'top16':Counter(), 'all_in_range':Counter()}
    active = [set(), set()]
    seen = [set(), set()]
    prior = set()
    totals = Counter()
    for eye, lamps in points:
        a,b,needed,extra,other,tied = point_sets(lamps, eye, *active)
        totals.update(displays=1, rank_ties=tied, required_lamp_displays=len(needed),
                      expanded_only_lamp_displays=len(extra), outside_nearby_lamp_displays=len(other))
        for i,(current,row) in enumerate(zip((a,b), stats.values())):
            prev = active[i]
            enter, leave = current-prev, prev-current
            lost = leave & needed & prior
            missing = needed-current
            row.update(resident_lamp_displays=len(current), entries=len(enter), exits=len(leave),
                       reentries=len(enter & seen[i]), transitions_with_exit=int(bool(leave)),
                       exits_still_required=len(lost), transitions_losing_required=int(bool(lost)),
                       missing_lamp_displays=len(missing), displays_missing_required=int(bool(missing)),
                       retained_beyond_add_lamp_displays=len(current-needed))
            row['peak_points'] = max(row['peak_points'],len(current))
            row['peak_missing'] = max(row['peak_missing'],len(missing))
            active[i] = current
            seen[i].update(current)
        prior = needed
    for i,row in enumerate(stats.values()):
        require(row['entries']-row['exits'] == len(active[i]) and
                row['entries']-row['reentries'] == len(seen[i]), 'membership balance')
        row['distinct'] = len(seen[i])
    return dict(**totals, **stats)


def poses(lamp, bounds):
    # The raster guard is part of the caster volume. Also report the subset
    # meeting the authored beam and sphere, separately from the draw test.
    origin = lamp.position
    reach = 1.5*lamp.radius
    dist = 0.
    if lamp.spot:
        rotation, (sx,sy,sz), fov = lamp.spot
        x,y,z = axes(rotation)
        ty = math.tan(.5*fov)
        tx = ty*sx/sy
        dist = .5*sy/ty
        origin = tuple(v+f*(.5*sz-dist) for v,f in zip(origin,z))
        kind = 'narrow' if max(tx,ty) <= 1.05 else 'wide'
    else:
        x,y,z = axes((0,0,0,1))
        kind = 'point'
    if kind == 'narrow':
        planes = [(z,x,y,tx,ty,max(dist,.001))]
    else:
        cube = [(z,x,y)]
        if not lamp.spot or tx > 1:
            cube.extend(((x,z,y),(neg(x),z,y)))
        if not lamp.spot or ty > 1:
            cube.extend(((y,x,z),(neg(y),x,z)))
        if not lamp.spot:
            cube.append((neg(z),x,y))
        planes = [(*basis,CELL/CORE,CELL/CORE,max(.05,dist+.01)) for basis in cube]
    guarded, direct, pairs = set(), set(), 0
    for center,half in bounds:
        offset = tuple(v-p for v,p in zip(center,origin))
        in_range = math.hypot(*(max(0.,abs(v-p)-h) for v,p,h in
                               zip(center,lamp.position,half))) < reach
        # A conservative broad phase against the full face volume. The
        # diagonal of the guarded cube is longer than the authored radius.
        if kind != 'narrow' and math.hypot(*offset) > 2*(dist+reach)+math.hypot(*half):
            continue
        beam = in_range and (not lamp.spot or overlaps(
            offset,half,z,x,y,tx,ty,max(dist,.001),dist+reach))
        for index,face in enumerate(planes):
            if overlaps(offset,half,*face,dist+reach):
                pairs += 1
                guarded.add(index)
                if beam:
                    direct.add(index)
    return Counter({kind:1,kind+'_faces':len(planes),'guarded_'+kind:len(guarded),
                    'beam_'+kind:len(direct),'caster_face_pairs':pairs})


def neg(axis):
    return tuple(-v for v in axis)


def footprint(row):
    row['points'] = row.pop('point',0)
    row['projectors'] = row['wide']+row['narrow']
    row['lamps'] = row['points']+row['projectors']
    row['faces'] = sum(row[k+'_faces'] for k in KINDS)
    row['guarded_faces'] = sum(row['guarded_'+k] for k in KINDS)
    row['beam_faces'] = sum(row['beam_'+k] for k in KINDS)
    require(row['beam_faces'] <= row['guarded_faces'] <= row['faces'], 'bad overlap')
    for scope in ('guarded','beam'):
        cube = row['point_faces']+row[scope+'_wide']
        narrow = row[scope+'_narrow']
        union = cube+narrow
        texels = cube*CELL**2+narrow*CORE**2
        row[scope+'_union'] = union
        row[scope+'_texels'] = texels
        row[scope+'_depth_MiB'] = round(texels*8/2**20,3)
        row[scope+'_full_MiB'] = round(texels*24/2**20,3)
        row[scope+'_with_remaining_128_MiB'] = round((texels+(row['faces']-union)*128**2)*24/2**20,3)
    return row


def pressures(s):
    # Independent cold admission at each sparse census. No camera movement
    # or unobserved between-packet membership is inferred for this estimate.
    old, new, *_ = point_sets(s.lamps, s.eye, set(), set())
    groups = {k:Counter() for k in ('qualified','nearby','top16','all_in_range')}
    for lamp in s.lamps:
        counts = poses(lamp,s.bounds)
        groups['qualified'].update(counts)
        if lamp.nearby:
            groups['nearby'].update(counts)
        if lamp.spot:
            distance = math.dist(lamp.position,s.eye)
            accept_old = lamp.nearby and distance-lamp.radius <= REACH
            accept_new = accept_old  # Only point admission uses the expanded influence sphere.
        else:
            accept_old = lamp.key in old
            accept_new = lamp.key in new
        if accept_old:
            groups['top16'].update(counts)
        if accept_new:
            groups['all_in_range'].update(counts)
    return {k:footprint(v) for k,v in groups.items()}


def peak(rows):
    result = {}
    for key in rows[0]:
        group = [r[key] for r in rows]
        fields = set().union(*(row.keys() for row in group))
        result[key] = dict(maxima={f:max(r[f] for r in group) for f in sorted(fields)},
                           peak_guarded=dict(max(group,key=lambda r:r['guarded_texels'])))
    return result


def historical(raw, frames, ref):
    # A submitted tile is a lighting observation. Its lamp key is NOT the
    # M1SP object slot, so historical and simulated sets never cross-join.
    counts = Counter()
    seen, old = set(), set()
    for _,_,_,lamps in layouts(raw,frames):
        points = {k for (pt,k) in lamps if pt}
        counts.update(lamp_displays=len(points), submitted_faces=sum(len(v[2]) for k,v in lamps.items() if k[0]),
                      displays_with_points=bool(points), reentries=len((points-old)&seen))
        counts['peak_points'] = max(counts['peak_points'],len(points))
        seen |= points
        old = points
    require(all(counts[k]==ref[k] for k in ('lamp_displays','submitted_faces','displays_with_points')),
            'historical point submissions changed')
    return dict(counts)


def study(earlier, walk):
    ref = json.loads(TARGET.with_name('point-density.json').read_bytes())['walks']['whole-avatar']
    angles = (walk/'packets/angles.bin').read_bytes()
    tiles = (walk/'packets/layouts.bin').read_bytes()
    require(sha(angles)==ref['angles_sha256'] and sha(tiles)==ref['layouts_sha256'],'wrong walk')
    frames = list(trace(angles))
    require(len(frames)==ref['displays']==1719 and all(f['far']==REACH for f in frames), 'trace length or reach')
    runs, inputs = [], []
    for folder in (earlier,walk):
        series = {}
        chain = hashlib.sha256()
        for tick in range(1,18):
            path = folder/'packets'/f'{tick}.m1'
            s = sample(path)
            if s:
                series[tick] = s
                chain.update(bytes.fromhex(s.digest))
        require(list(series)==list(range(6,18)),'wrong world sequence')
        inputs.append(dict(world_samples=len(series),census_digest_chain_sha256=chain.hexdigest()))
        runs.append(series)
    sequence, positions, ticks = [], [], []
    first_origin = struct.unpack_from('<3d',angles,12+16)
    for i,frame in enumerate(frames):
        start = 12+i*944
        eye = struct.unpack_from('<3f',angles,start+56)
        require(struct.unpack_from('<3d',angles,start+16)==first_origin,'unexpected origin change')
        if frame['sample']:
            ticks.append(frame['sample'])
            current = runs[1][ticks[-1]]
            require(current.eye==eye and current.origin==first_origin,'camera and packet mismatch')
        require(ticks,'missing initial state')
        sequence.append((eye,current.lamps))
        positions.append(eye)
    require(ticks==list(runs[1]),'missing scene snapshot')
    chain = hashlib.sha256()
    for tick in range(9,18):
        chain.update(bytes.fromhex(runs[1][tick].digest))
    require(chain.hexdigest()==json.loads(TARGET.with_name('schedule-demand.json').read_bytes())
            ['census_digest_chain_sha256'],'census mismatch')
    samples = [s for series in runs for s in series.values()]
    rows = [pressures(s) for s in samples]
    return dict(spdx='GPL-3.0-or-later', inputs=inputs, angles_sha256=sha(angles), layouts_sha256=sha(tiles),
                submitted=historical(tiles,frames,ref),
                point_admission=dict(held=replay(sequence),
                    final_scene=replay((eye,current.lamps) for eye in positions)),
                capacity=dict(world_samples=len(samples), known_bounds_max=max(len(s.bounds) for s in samples),
                    unknown_bounds_max=max(s.unknown for s in samples),
                    packet_eligible_max={k:max(s.eligible[k] for s in samples) for k in ('points','projectors')},
                    core=CORE, guard=GUARD, cell=CELL, cells_in_8192=(SIDE//CELL)**2,
                    buddy_cells_in_8192=(SIDE//1024)**2, groups=peak(rows)),
                limits=[
                    'The trace supplies every eye. Held uses the latest of twelve sparse world censuses until the next sample. Final scene freezes the last census throughout to isolate eye motion. Neither estimates per-frame object changes.',
                    'Top16 replays nearby picks by distance with a stable key tie break. Held records remain eligible when picks are underfilled. All-in-range admits nearby qualified points at 1.5 times the authored radius and rechecks every held point. Both admit at 128 m and retain through 140.8 m from the respective sphere. Projector range is unchanged.',
                    'Required means within the expanded add range. Exits still required count consecutive required samples with an admission loss. Submitted counts come from separate historical lighting calls. No identity join, shading, or image conclusions are implied.',
                    'Capacity uses independent cold starts at 24 census instants. Maxima may be from different samples. Peak guarded is one simultaneous maximum by packed protected texels. The eligible packet bit precedes shadow-specific thresholds.',
                    'The guarded proxy tests each face against known avatar boxes padded by 0.5 m. Beam also requires the same box to meet the authored beam and radial influence. Both count a shared face once. Live appearance filters and unknown bounds can change demand.',
                    'Union protects every point face plus the indicated avatar projector faces. Cube faces include a 16-texel guard per side. Narrow projectors have no guard. Paired D32F costs 8 bytes per texel, adding paired RGBA16 gives 24 total. Packed sizes omit fragmentation, allocation metadata and other renderer storage.'
                ])


def checks():
    # The seventeenth lamp trades rank while both lie inside the add radius.
    pool = [Lamp((i,1),True,(0,0,0),3) for i in range(15)]
    pool += [Lamp((15,1),True,(10,0,0),3), Lamp((16,1),True,(-10,0,0),3)]
    result = replay([((x,0,0),pool) for x in (-1,1,-1)])
    require(result['top16']['exits_still_required']==2 and result['top16']['reentries']==1
            and result['all_in_range']['peak_points']==17 and result['all_in_range']['exits']==0,
            'rank churn control')
    absent = Lamp((1,1),False,(0,0,0),4)
    require(not point_sets([absent],(0,0,0),set(),set())[1], 'unseen light admitted')
    one = Lamp((1,1),True,(0,0,0),4)
    previous = set()
    for distance,count in ((135,0),(134,1),(146.8,1),(146.81,0),(135,0)):
        _,previous,*_ = point_sets([absent if previous else one],(distance,0,0),set(),previous)
        require(len(previous)==count,'expanded range hysteresis')
    require(not point_sets([], (0,0,0), {one.key}, {one.key})[1], 'stale resident')
    replaced = Lamp((1,2),True,(0,0,0),4)
    a,b,*_ = point_sets([replaced], (135,0,0), {one.key}, {one.key})
    require(not a and not b, 'generation inherited retention')
    a,b,*_ = point_sets([one], (0,0,0), {one.key}, set())
    require(a==b=={one.key}, 'underfilled legacy hold or off-list admission')
    test = poses(one,[((0,0,0),(1,1,1))]*2)
    require(test['guarded_point']==test['beam_point']==6 and test['caster_face_pairs']==12,
            'shared cube coverage')
    spot = Lamp((2,1),True,(0,0,0),6,((0,0,0,1),(1,1,1),math.pi/2))
    hits = poses(spot,[((0,0,-2),(.1,.1,.1)),((0,0,2),(.1,.1,.1))])
    require(hits['caster_face_pairs']==hits['beam_narrow']==1, 'behind projector')
    wide = Lamp((3,1),True,(0,0,0),6,((0,0,0,1),(1,1,1),2.))
    side = poses(wide,[((3,0,.5),(.1,.1,.1))])
    require(side['wide_faces']==5 and side['guarded_wide']==1 and not side['beam_wide'],
            'side face beyond the beam')
    require(footprint(test+hits)['guarded_texels']==6*CELL**2+CORE**2,'guard or union')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('earlier',type=Path)
    parser.add_argument('walk',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    checks()
    result = study(args.earlier,args.walk)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    require(result==json.loads(TARGET.read_bytes()),'replay drift')
    print(json.dumps(result['point_admission'],indent=2))
    for label,group in result['capacity']['groups'].items():
        print(label,group['maxima']['points'],group['maxima']['projectors'],
              group['peak_guarded']['guarded_union'],group['peak_guarded']['guarded_full_MiB'])
