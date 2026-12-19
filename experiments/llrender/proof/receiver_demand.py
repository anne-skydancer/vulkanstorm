# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay full-box lamp demand and separately audit historical receiver tile widths."""
import argparse
from collections import Counter, defaultdict
import csv
import hashlib
import json
import math
from pathlib import Path
import struct

from light_layouts import layouts
from replay import require, sha
import schedule_demand as sd
from schedule_triangles import projections
from tilt import trace
from venue_layouts import geometry, KINDS

TARGET = sd.EVIDENCE/'receiver-demand.json'
SIDES = (2048, 4096, 8192)


def floor_width(side, count, base_area):
    """Mirror llshadowreceiver::floorWidth. Reserve the full square per request."""
    capacity = side**2
    if not count or base_area >= capacity:
        return 0
    spare = min(capacity//4, capacity-base_area)
    return next((w for w in (512, 256, 128) if w*w*count <= spare), 0)


def pressure(count):
    # Test the normal case at the 60% base shrink threshold. The quarter
    # reserve binds at any base utilisation <= 75%. Actual occupancy is absent.
    floors = {str(s):floor_width(s, count, 3*s*s//5) for s in SIDES}
    charge = floors['8192']**2*count
    return dict(faces=count, floors_at_60pct_base=floors,
                reserved_texels_8192=charge, reserved_pct_8192=round(100*charge/8192**2, 5))


def requests(lamps, bounds):
    """Return one key per overlapping interior. Ignore the old 24-face cap."""
    active = set()
    for lamp in lamps:
        hit = sd.demand(lamp, bounds, sd.PAD)
        if not hit or not hit.faces:
            continue
        # Label the selected faces in local lamp coordinates. A rotating
        # projector retains its face slots even when the world axes move.
        key, spot, pose, _ = lamp
        basis = sd.axes(pose[3:7] if spot else (0, 0, 0, 1))
        before = len(active)
        for view in projections(lamp, bounds):
            kind = dict(point='point', wide_spot='wide_projector', spot='narrow_projector')[view.family]
            dot = [sum(a*b for a,b in zip(axis, view.axes[2])) for axis in basis]
            axis = max(range(3), key=lambda i:abs(dot[i]))
            require(abs(dot[axis]) > .999, 'ambiguous lamp face')
            active.add((key, kind, axis, dot[axis] > 0))
        require(len(active)-before == hit.faces, 'inconsistent core overlap')
    return active


def estimate(folder):
    ref = json.loads((sd.EVIDENCE/'schedule-demand.json').read_bytes())
    angles = (folder/'packets/angles.bin').read_bytes()
    require(sha(angles) == ref['angles_sha256'] and
            sha((folder/'session.json').read_bytes()) == ref['session_sha256'], 'wrong census walk')
    frames = list(trace(angles))
    samples = {}
    chain = hashlib.sha256()
    for row in ref['samples']:
        i = row['display']-1
        tick = row['tick']
        require(frames[i]['sample'] == tick, 'mismatched main display')
        eye = struct.unpack_from('<3f', angles, 12+i*944+56)
        avatars, lamps, digest = sd.census(folder, tick, eye)
        chain.update(bytes.fromhex(digest))
        samples[tick] = avatars, lamps, frames[i]['elapsed_ms']
    require(list(samples) == list(sd.TICKS) and chain.hexdigest() == ref['census_digest_chain_sha256'],
            'wrong census sequence')
    common = set.intersection(*(set(a) for a,_,_ in samples.values()))
    candidates = []
    for key in common:
        distances = [a[key][0] for a,_,_ in samples.values()]
        if max(distances)-min(distances) < .002:
            candidates.append(key)
    require(len(candidates) == 1, 'ambiguous camera-follow proxy')
    rows = []
    previous, last = set(), None
    for row in ref['samples']:
        tick = row['tick']
        avatars, lamps, now = samples[tick]
        active = requests(lamps, avatars[candidates[0]][1])
        groups = len({key for key, *_ in active})
        require(groups == row['padded']['lamps'] and len(active) == row['padded']['faces'],
                'different uncapped receiver demand')
        counts = Counter(kind for _,kind,_,_ in active)
        rows.append(dict(tick=tick, elapsed_since_previous_ms=round(now-last, 3) if last is not None else None,
                         lamps=groups, faces_by_kind={k:counts[k] for k in KINDS},
                         current=pressure(len(active)),
                         retaining_previous=pressure(len(previous | active))))
        previous, last = active, now
    return dict(angles_sha256=ref['angles_sha256'], census_digest_chain_sha256=chain.hexdigest(),
                padding_m=sd.PAD, rows=rows)


def historical(folder):
    """Cross-check selected probes against actual light submissions in a different walk."""
    ref = json.loads((sd.EVIDENCE/'avatar-load.json').read_bytes())['selected']
    raw = {name:(folder/'packets'/name).read_bytes() for name in ref['inputs']}
    require({k:sha(v) for k,v in raw.items()} == ref['inputs'], 'wrong historical probe walk')
    frames = list(trace(raw['angles.bin']))
    first = next(i+1 for i,f in enumerate(frames) if f['sample'] == 14)
    require((first,len(frames)) == (ref['first_display'],ref['last_display']), 'historical interval changed')
    by_display = defaultdict(list)
    for row in csv.DictReader(raw['avatar.csv'].decode('ascii').splitlines()):
        d = int(row['display'])
        if d >= first and int(row['lamp']):
            by_display[d].append(row)
    hist = {kind:Counter() for kind in KINDS}
    for d,_,_,lamps in layouts(raw['layouts.bin'], frames):
        used = set()
        for r in by_display.pop(d, []):
            key, point = int(r['lamp']), r['point'] == '1'
            fov, aspect, sizes = lamps[point,key]
            width = sizes[int(r['face'])]
            require(key not in used and r['consumed'] == r['measured'] == '1' and width == int(r['size']),
                    'unpaired selected face')
            used.add(key)
            kind, _ = geometry(point, fov, aspect)
            hist[kind][width] += 1
    require(not by_display and hist['point'].total() == ref['point_probe']['faces'] and
            sum(hist[k].total() for k in KINDS[:2]) == ref['projector_probe']['faces'],
            'unaccounted selected faces')
    summary = {}
    for kind, counts in hist.items():
        summary[kind] = dict(probes=counts.total(),
                             widths={str(w):n for w,n in sorted(counts.items())},
                             below_512=sum(n for w,n in counts.items() if w < 512))
    return dict(inputs=ref['inputs'], first_display=first, last_display=len(frames), kinds=summary)


def checks():
    require([floor_width(8192,n,0) for n in (0,1,64,65,256,257,1024,1025)] ==
            [0,512,512,256,256,128,128,0], 'reserve thresholds')
    require(floor_width(2048,1,2048**2-512**2+1) == 256 and
            floor_width(2048,1,2048**2) == 0, 'base layout priority')
    pose = (0,0,0,0,0,0,1,1,1,1)
    lamp = (1,1,1,math.pi/2,0,0,2,1,0)
    point = ((1,1),False,pose,lamp)
    narrow = ((2,1),True,pose,lamp)
    wide = ((3,1),True,pose,(*lamp[:3],2.7,*lamp[4:]))
    faces = requests([point,narrow,wide],(-1,-1,-1,1,1,1))
    require(Counter(f[1] for f in faces) == dict(point=6, narrow_projector=1, wide_projector=5),
            'missing seam faces')
    require(not requests([narrow,wide],(-.1,-.1,1,.1,.1,2)), 'outside beam')
    require(not requests([point],(3.5,0,0,4,.1,.1)), 'range boundary')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('whole', type=Path)
    parser.add_argument('selected', type=Path)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    checks()
    result = dict(spdx='GPL-3.0-or-later', census=estimate(args.whole),
                  historical=historical(args.selected),
                  limits=[
                      'Nine sparse samples of the unique camera-follow proxy. All padded box intersections with range, beam and face interior count. No guard-only casters, visibility test or old face cap. Model uses selected projectors and up to sixteen eligible nearby points. Runtime held lights are unknown.',
                      'Retaining the preceding census in full is a pressure scenario. The one-second hold also depends on intermediate displays absent from the sample. Actual retained counts are unknown.',
                      'Widths assume ordinary requests use 60% of the atlas. Reserve counts the entire square including guards, even if ordinary detail is already higher. Actual extra area, fragmentation, resize latency and frame time are unmeasured.',
                      'Historical widths are paired submissions from another walk. The earlier diagnostic selected at most ten overlapping lamps per display and one face per lamp. Its sample cannot establish complete avatar coverage or identify lights in later video.'
                  ])
    if args.record:
        TARGET.write_text(json.dumps(result, indent=2, allow_nan=False)+'\n', encoding='utf-8', newline='\n')
    require(result == json.loads(TARGET.read_bytes()), 'receiver demand evidence drift')
    for row in result['census']['rows']:
        print(row['tick'],row['faces_by_kind'],row['current']['faces'],row['retaining_previous']['faces'])
    print(result['historical']['kinds'])
