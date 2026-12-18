# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay a whole-lamp avatar admission proxy over sparse private M1SP censuses."""
import argparse
from dataclasses import dataclass
import hashlib
import json
import math
from pathlib import Path
import struct

from replay import ATTACHED, AVATAR, CONTROL, PROJECTOR, UNKNOWN, decode, require, sha
from tilt import trace

EVIDENCE = Path(__file__).resolve().parents[1] / 'evidence'
TICKS = range(9, 18)
CAP = 24
PAD = .5


def axes(rotation):
    """Local X, Y and minus Z in agent space (LLQuaternion xyzw)."""
    x,y,z,w = rotation
    return ((1-2*(y*y+z*z), 2*(x*y+w*z), 2*(x*z-w*y)),
            (2*(x*y-w*z), 1-2*(x*x+z*z), 2*(y*z+w*x)),
            (-2*(x*z+w*y), -2*(y*z-w*x), 2*(x*x+y*y)-1))


def overlaps(offset, half, forward, right, up, tx, ty, near, far):
    """Conservative AABB vs six inward planes and the pyramid's world bounds."""
    for axis in range(3):
        spread = abs(right[axis])*tx + abs(up[axis])*ty
        lo,hi = forward[axis]-spread,forward[axis]+spread
        if (offset[axis]+half[axis] < min(near*lo,far*lo) or
                offset[axis]-half[axis] > max(near*hi,far*hi)):
            return False
    depth = sum(d*n for d,n in zip(offset,forward))
    spread = sum(h*abs(n) for h,n in zip(half,forward))
    if depth+spread < near or depth-spread > far:
        return False
    for axis,tangent in ((right,tx),(up,ty)):
        for side in (-1,1):
            normal = [tangent*f + side*a for f,a in zip(forward,axis)]
            if sum(d*n+h*abs(n) for d,h,n in zip(offset,half,normal)) < 0:
                return False
    return True


@dataclass(frozen=True)
class Demand:
    key: tuple
    faces: int
    energy: float
    direct: bool


def demand(lamp, bounds, pad):
    key,spot,pose,light = lamp
    center = [(a+b)*.5-p for a,b,p in zip(bounds,bounds[3:],pose)]
    half = [(b-a)*.5+pad for a,b in zip(bounds,bounds[3:])]
    reach = 1.5*light[6]
    distance = math.sqrt(sum(max(0,abs(d)-h)**2 for d,h in zip(center,half)))
    if distance >= reach:
        return None
    # deferredUtil.glsl uses the prim centre for range, not the projection origin.
    falloff = max(0,.5*light[7])
    attenuation = 2*((1-distance/reach)/(1+falloff))**2
    energy = max(light[:3])*attenuation
    offset = center
    basis = axes((0,0,0,1))
    near,far = .05,reach
    if spot:
        basis = axes(pose[3:7])
        right,up,forward = basis
        sx,sy,sz = pose[7:]
        ty = math.tan(.5*light[3])
        tx = ty*sx/sy
        dist = .5*sy/ty
        offset = [v+(dist-.5*sz)*n for v,n in zip(center,forward)]
        far += dist
        if not overlaps(offset,half,forward,right,up,tx,ty,max(dist,.001),far):
            return None
        if max(tx,ty) <= 1.05:
            return Demand(key,1,energy,True)
        near = max(near,dist+.01)
    faces = 0
    for index,axis in enumerate(basis):
        if spot and ((index==0 and tx<=1) or (index==1 and ty<=1)):
            continue
        right,up = basis[(index+1)%3],basis[(index+2)%3]
        for sign in (-1,1):
            if spot and index==2 and sign<0:
                continue
            forward = [sign*n for n in axis]
            faces += overlaps(offset,half,forward,right,up,1,1,near,far)
    # Beam and sphere overlap are the directness test even if no near-clipped
    # cube face sees the unpadded box.
    return Demand(key,faces,energy,True)


def admit(demands, previous):
    def rank(d):
        score = d.energy*(1 if d.direct else .25)*(1.2 if d.key in previous else 1)
        return -score,d.key
    chosen = []
    left = CAP
    for group in sorted(demands,key=rank):
        if group.faces <= left:
            left -= group.faces
            chosen.append(group)
    total = sum(d.energy for d in demands)
    covered = sum(d.energy for d in chosen)
    faces = sum(d.faces for d in demands)
    return ({d.key for d in chosen},
            dict(lamps=len(demands),faces=faces,admitted_lamps=len(chosen),admitted_faces=CAP-left,
                 face_fraction=round((CAP-left)/faces,6) if faces else None,
                 energy_fraction=round(covered/total,6) if total else None))


def checks():
    pose = (0,0,0,0,0,0,1,1,1,1)
    light = (1,1,1,math.pi/2,0,0,2,1,0)
    cube = ((1,1),False,pose,light)
    beam = ((1,1),True,pose,light)
    require(demand(cube,(-1,-1,-1,1,1,1),0).faces==6,'cube origin')
    hit = demand(beam,(-.1,-.1,-2,.1,.1,-1.5),0)
    require(hit.faces==1 and math.isclose(hit.energy,2/9),'spot attenuation')
    require(not demand(beam,(-.1,-.1,1,.1,.1,2),0),'behind projector')
    require(not demand(cube,(3,0,0,4,1,1),0),'range limit')
    groups = [Demand((i,),5,1,True) for i in range(5)]
    groups += [Demand((5,),4,.9,True),Demand((6,),1,2,False)]
    selected,_ = admit(groups,{(4,)})
    require(selected=={(0,),(1,),(2,),(4,),(5,)},'resident priority or partial group')


def census(folder, tick, eye):
    details = {}
    scene = decode((folder/'packets'/f'{tick}.m1').read_bytes(),details=details)
    require(scene.world and scene.tick==tick, 'wrong census')
    avatars,spots,points = {},[],[]
    for slot,item in scene.items.items():
        pose,light = details[slot][:2]
        if item.flags&AVATAR and not item.flags&(CONTROL|UNKNOWN):
            avatars[item.key] = math.dist(eye,pose[:3]),item.box
        if not item.lights or not item.selected or item.flags&ATTACHED or min(pose[7:])<=0:
            continue
        power = sum(v*v for v in light[:3])
        if item.flags&PROJECTOR:
            if power>=.001 and 0<light[3]<3.1:
                spots.append((item.key,True,pose,light))
        elif power>=.02 and light[6]>=2.5:
            points.append((item.key,False,pose,light))
    points.sort(key=lambda lamp: (math.dist(eye,lamp[2][:3]),lamp[0]))
    return avatars,spots+points[:16],scene.digest


def measure(folder):
    session = (folder/'session.json').read_bytes()
    angles = (folder/'packets'/'angles.bin').read_bytes()
    reference = json.loads((EVIDENCE/'whole-avatar.json').read_bytes())
    require(sha(angles)==reference['angles_sha256'] and
            json.loads(session)['binary_sha256']==reference['build']['binary_sha256'],
            'wrong source session')
    displays = {frame['sample']:i+1 for i,frame in enumerate(trace(angles)) if frame['sample'] in TICKS}
    require(list(displays)==list(TICKS), 'missing census')
    samples = {}
    stream = hashlib.sha256()
    for tick,display in displays.items():
        # M1VT v1 puts agent-space eye after five doubles and four words.
        eye = struct.unpack_from('<3f',angles,12+(display-1)*944+56)
        avatars,lamps,digest = census(folder,tick,eye)
        stream.update(bytes.fromhex(digest))
        samples[tick] = avatars,lamps
    common = set.intersection(*(set(avatars) for avatars,_ in samples.values()))
    candidates = []
    for key in common:
        distances = [avatars[key][0] for avatars,_ in samples.values()]
        if max(distances)-min(distances)<.002:
            candidates.append(key)
    require(len(candidates)==1,'ambiguous camera-follow proxy')
    previous,unpadded_previous = set(),set()
    rows = []
    for tick,(avatars,lamps) in samples.items():
        bounds = avatars[candidates[0]][1]
        padded,unpadded = [],[]
        for lamp in lamps:
            full = demand(lamp,bounds,PAD)
            direct = demand(lamp,bounds,0)
            if direct and direct.faces:
                require(full and full.faces>=direct.faces,'non-monotonic overlap')
                unpadded.append(direct)
            if full and full.faces:
                padded.append(Demand(full.key,full.faces,full.energy,bool(direct)))
        previous,a = admit(padded,previous)
        unpadded_previous,b = admit(unpadded,unpadded_previous)
        rows.append(dict(tick=tick,display=displays[tick],padded=a,unpadded=b))
    return dict(spdx='GPL-3.0-or-later',session_sha256=sha(session),angles_sha256=sha(angles),
                census_digest_chain_sha256=stream.hexdigest(),face_cap=CAP,padding_m=PAD,
                policy='Rank whole lamps by peak linear RGB times legacy attenuation at nearest AABB point. '
                       'Multiply by 0.25 for padded-only overlap and 1.2 for prior admission. '
                       'Skip a lamp if all overlapping faces cannot fit.',
                fractions='Admitted over demanded faces and unweighted per-lamp energy, each within its own padding model.',
                limits=[
                    'Self is inferred as the unique non-control avatar with stable eye distance across all nine samples.',
                    'Nearby eligible projectors and sixteen nearest eligible points only. No actual atlas layout, '
                    'guard bands, history of held lamps, other avatars, time cap, or per-frame scheduling.',
                    'Censuses are sparse. Simulated residency uses the previous census independently for each model.',
                    'Beam and range estimate potential self reception only. They cannot veto casting on the world. '
                    'Energy excludes cookies, occlusion, surface response and projected area. No measured light or FPS.'
                ],samples=rows)


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    checks()
    result = measure(args.folder)
    path = EVIDENCE/'schedule-demand.json'
    if args.record:
        path.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    require(result==json.loads(path.read_bytes()),'schedule evidence mismatch')
    for name in ('padded','unpadded'):
        models = [s[name] for s in result['samples']]
        print(name, 'faces', min(m['faces'] for m in models), max(m['faces'] for m in models),
              'minimum proxy energy fraction', min(m['energy_fraction'] for m in models))
