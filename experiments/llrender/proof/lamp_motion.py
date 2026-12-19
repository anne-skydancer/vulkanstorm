# SPDX-License-Identifier: GPL-3.0-or-later
"""What moved between sparse M1 samples? Keep only anonymous counts and motion magnitudes."""
import argparse
from collections import Counter
import json
import math
from pathlib import Path

from replay import ATTACHED, PROJECTOR, decode, require, sha
from schedule_demand import axes, TICKS

OUT = Path(__file__).resolve().parents[1]/'evidence'/'lamp-motion.json'


def measure(folder):
    counts, moved, hashes, prior = Counter(), [], [], {}
    intervals = []
    for tick in TICKS:
        details = {}
        packet = (folder/'packets'/f'{tick}.m1').read_bytes()
        scene = decode(packet,details=details)
        require(scene.world and scene.tick==tick,'missing room')
        hashes.append(sha(packet))
        current = {}
        faces = 0
        for slot,item in scene.items.items():
            if not (item.lights and item.selected and item.flags&PROJECTOR) or item.flags&ATTACHED:
                continue
            pose,light = details[slot][:2]
            if min(pose[7:])<=0 or sum(x*x for x in light[:3])<.001 or not 0<light[3]<3.1:
                continue
            ty = math.tan(.5*light[3])
            tx = ty*pose[7]/pose[8]
            if max(tx,ty)<=1.05:
                continue
            sides = 5 if min(tx,ty)>1 else 3
            forward = axes(pose[3:7])[-1]
            pos = tuple(pose[j]+forward[j]*(pose[9]*.5-pose[8]*.5/ty)+scene.origin[j] for j in range(3))
            key = item.key
            current[key] = (pos,pose[3:7],pose[7:],light[3],light[6],sides)
            if key not in prior:
                continue
            old,rotation,scale,fov,radius,n = prior[key]

            def delta(a,b):
                return max(abs(x-y) for x,y in zip(a,b))

            kind = 'static'
            if sides!=n:
                kind = 'layout'
            elif delta(pos,old)>.001:
                kind = 'origin'
                moved.append(math.dist(pos,old))
            elif delta(pose[7:],scale)>.001 or abs(fov-light[3])>.0001 or abs(light[6]-radius)>.01:
                kind = 'shape'
            elif min(delta(rotation,pose[3:7]),delta(rotation,[-x for x in pose[3:7]]))>.0001:
                kind = 'orientation'
            counts[kind]+=1
            if kind!='static':
                faces+=sides
        if prior:
            intervals.append(faces)
        prior = current
    require(len(intervals)==len(TICKS)-1,'missing intermediate census')
    return dict(packets_sha256=sha(''.join(hashes).encode()),pairs=dict(counts),changed_faces=intervals,
                moved_m=sorted(round(d,5) for d in moved))


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('rooms',type=Path,nargs='+')
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    result = dict(spdx='GPL-3.0-or-later',ticks=list(TICKS),rooms=[measure(f) for f in args.rooms],
                  limits=['Selected wide projectors shared by adjacent censuses. New and removed lamps excluded.',
                          'First differing field in priority order. Uses extracted transforms, not render interpolation.',
                          'Counts are possible pose invalidations, not measured redraws or a match to another session.'])
    if args.record:
        OUT.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print([(r['pairs'],r['changed_faces']) for r in result['rooms']])
