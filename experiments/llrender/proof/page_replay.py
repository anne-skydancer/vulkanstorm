# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure invalidation pressure on local M1SP v1 captures. No viewer or image inputs."""
import argparse
from hashlib import sha256
import json
from pathlib import Path

import numpy as np

from replay import ATTACHED, AVATAR, CONTROL, PROJECTOR, RIGGED, UNKNOWN, History, decode, require
from residency import Page, overlaps
from vectors import SIDE

OUTPUT = Path(__file__).resolve().parents[1]/'evidence/page-replay.json'


def pages_at_end(snapshot, publication):
    """Assume 30 old pages per current point source. No inferred screen demand."""
    reset,events = publication
    lights = [x for x in snapshot.items.values() if x.lights and not x.flags & PROJECTOR]
    changed = {key for _,kind,key,_,_ in events if kind=='light'}
    count = len(lights)
    summary = dict(eligible_points=count,changed_or_new=sum(x.key in changed for x in lights),
                   potential_pages=30*count,global_reset=reset)
    if reset:
        return dict(**summary,retained=0,unbounded=sum(bool(o.flags&UNKNOWN) and o.point_caster
                                                        for o in snapshot.items.values()))
    boxes = sorted({b for _,kind,_,_,b in events if kind=='caster'})
    array = np.asarray(boxes,dtype=float).reshape(-1,6)
    max_coord = np.abs(array).max(initial=1.)
    kept = kept_roots = 0
    enclosing = np.ones(len(array),dtype=bool)
    for light in lights:
        if light.key in changed:
            continue
        # Reject only boxes wholly outside the expanded spherical range.
        # The expansion dominates the per-box epsilon in overlaps().
        source = light.emitter
        pos = np.array([(a+b)*.5 for a,b in zip(source,source[3:])])
        enclosing &= ((array[:,:3]<=pos)&(pos<=array[:,3:])).all(axis=1)
        radius = (source[3]-source[0])*.5
        margin = 2.e-6*max(radius,max_coord,*map(abs,source))
        delta = np.maximum(0.,np.maximum(array[:,:3]-pos,pos-array[:,3:]))
        nearby = [boxes[i] for i in np.flatnonzero(np.sum(delta**2,axis=1)<=(radius+margin)**2)]
        for face in range(6):
            root = Page(light.key,face,1,0,0)
            if not any(overlaps(root,source,b,2,SIDE) for b in nearby):
                kept_roots += 1
                kept += 5
                continue
            for i in range(4):
                child = Page(light.key,face,2,i%2,i//2)
                if not any(overlaps(child,source,b,2,SIDE) for b in nearby):
                    kept += 1
    return dict(**summary,unique_changed_boxes=len(boxes),retained=kept,retained_roots=kept_roots,
                boxes_enclosing_all_unchanged_lights=int(enclosing.sum()) if count>summary['changed_or_new'] else 0)


def static_trial(snapshot, publication, candidates, held):
    # Freeze membership at sample 16, before observing sample 17. A moved
    # object must be erased from the old static footprint. Its new footprint
    # is part of the overlay, as are new objects and all uncertain geometry.
    # A missing overlay invalidates the combined lookup even on a base hit.
    static = {k for k,age in candidates.items() if age>=held}
    old_events = [e for e in publication[1] if e[1]=='light' or (e[0]=='old' and e[2] in static)]
    remaining = static-{e[2] for e in old_events if e[1]=='caster'}
    current = {x.key for x in snapshot.items.values() if x.point_caster}
    require(remaining<=current,'orphaned base caster')
    return dict(held_samples=held,original_base=len(static),remaining_base=len(remaining),
                overlay=len(current-remaining),base_only=pages_at_end(snapshot,(False,old_events)))


def inspect(folder):
    paths = sorted(folder.glob('*.m1'),key=lambda p:int(p.stem))
    require(len(paths)==17 and not list(folder.glob('*.partial')),'incomplete original session')
    histories = [History(),History(point_shadows=True)]
    summary = sha256()
    rows = []
    for tick,path in enumerate(paths,1):
        snap = decode(path.read_bytes())
        require(snap.tick==tick and snap.world==(tick>5),'unexpected sample order')
        summary.update(bytes.fromhex(snap.digest))
        raw,point = [h.publish(snap) for h in histories]
        if not snap.world:
            continue
        if snap.tick==16:
            previous = snap
            candidates = {x.key:1+snap.tick-histories[1].version[x.key[0]] for x in snap.items.values()
                          if x.point_caster and not x.uncertain and
                          not x.flags & (ATTACHED|AVATAR|CONTROL|RIGGED|UNKNOWN)}
        missing = [obj for obj in snap.items.values() if obj.casts and obj.flags&UNKNOWN]
        rows.append((raw[0],point[0],sum(not o.point_caster for o in missing),
                     sum(bool(o.flags&CONTROL) for o in missing)))
    require(len(rows)==12 and snap.tick==17 and snap.world,'unexpected sample window')
    require(previous.origin==snap.origin and previous.tick+1==snap.tick,'invalid static trial boundary')
    controllers = {x.key for x in snap.items.values() if x.point_caster and x.flags&CONTROL}
    return dict(packet_series_sha256=summary.hexdigest(),world_samples=len(rows),
                generic_resets=sum(r[0] for r in rows),point_resets=sum(r[1] for r in rows),
                sky_without_bounds=sorted(set(r[2] for r in rows)),
                control_avatars_without_bounds=sorted(set(r[3] for r in rows)),
                linked_to_controllers=sum(x.parent in controllers for x in snap.items.values()),
                last_transition=pages_at_end(snap,point),
                static_trials=[static_trial(snap,point,candidates,held) for held in (3,5,7)])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('packets',type=Path,nargs=3,metavar='PACKETS')
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    report = dict(spdx='GPL-3.0-or-later',
                  scope='Three closed M1SP v1 observations in capture order. Only the last transition per session is tested for page reuse. No raster or screen coverage implied.',
                  split='Base is fixed at sample 16 from previously stable known candidates. Sample 17 may retain base work only. Every other caster still requires a current overlay. Unknown coverage blocks final reuse.',
                  sessions=[inspect(folder) for folder in args.packets])
    payload = (json.dumps(report,indent=2,allow_nan=False)+'\n').encode()
    if args.record:
        OUTPUT.write_bytes(payload)
    require(OUTPUT.read_bytes()==payload,'capture summary mismatch')
    print('PASS. Verified point-shadow invalidation on three packet series.')
