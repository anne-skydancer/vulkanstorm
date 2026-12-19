# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline geometric limit on dynamic shadow caster visits in two M1SP series."""
import argparse
from collections import Counter
import hashlib
import json
import math
from pathlib import Path
import re

import virtual_replay as vr
from replay import require

TARGET = vr.TARGET.with_name('caster-reach.json')
VIEW = TARGET.parents[3]/'indra/newview'
MIN_TILE = 64
SHIFT, METRES, FLOOR, CAP = .025, .045, 1.4, 12.
POLICIES = ('uniform_512_interior', 'requested_pages_else_64', 'uniform_64_total')


def support(radius, apex, far, tangent, interior):
    """Sufficient bound in exact arithmetic, centred on the physical lamp.

    A lookup starts inside R = 1.5 * authored radius. The weight of the
    normal offset is at most lit_g and the light-direction offset at most
    1-lit_g, so the two together move it by <= 25 mm. Even after a cube
    face change, its positive axial depth cannot exceed the far plane.

    At that depth, w bounds either texel pitch. The metric cap on rotated
    blocker search AND PCF is monotone in pitch, including the 1.4 texel
    floor. Add one texel per axis for the bilinear footprint and another
    for slack. Cube guards are in the raster frustum, not in the interior
    count. A clamped edge only shortens the footprint.

    Conventional z(d) = c0 - c1/d increases strictly. The constant bias
    and receiver-plane terms only lower the reference. Thus a depth that
    affects either pass lies on the segment from the virtual apex to this
    tap at receiver depth. A ball enclosing both endpoints contains the
    entire segment, even when a projector origin lies outside R.
    """
    if not all(math.isfinite(x) and x > 0 for x in (radius, far, tangent, interior)):
        return math.inf
    if not math.isfinite(apex) or apex < 0:
        return math.inf
    w = 2*far*tangent/interior
    disc = min(CAP*w, max(METRES, FLOOR*w))
    return max(apex, radius + SHIFT + disc + 2*math.sqrt(2)*w)


def distance(position, box):
    if box is None:
        return 0.  # unknown must survive
    center, half = box
    if not all(math.isfinite(x) for x in (*position, *center, *half)) or min(half) < 0:
        return 0.
    return math.hypot(*(max(0., abs(c-p)-h) for c,p,h in zip(center,position,half)))


def geometry(lamp):
    """Yield the unguarded local axes for each emitted face and its beam."""
    if lamp.spot:
        rotation, (sx,sy,sz), fov = lamp.spot
        x,y,z = vr.axes(rotation)
        ty = math.tan(.5*fov)
        tx = ty*sx/sy
        d = .5*sy/ty
        shift = .5*sz-d
        kind = 'narrow' if max(tx,ty) <= 1.05 else 'wide'
        beam = (z,x,y,tx,ty,max(.001,d))
    else:
        x,y,z = vr.axes((0,0,0,1))
        d = shift = 0.
        kind, beam = 'point', None
    faces = [(z,x,y)]
    if kind != 'narrow':
        if not beam or tx > 1:
            faces.extend(((x,z,y),(vr.neg(x),z,y)))
        if not beam or ty > 1:
            faces.extend(((y,x,z),(vr.neg(y),x,z)))
        if not beam:
            faces.append((vr.neg(z),x,y))
    origin = tuple(c+shift*a for c,a in zip(lamp.position,z))
    return kind, origin, abs(shift), d, beam, faces


def evaluate(lamp, bounds):
    kind, origin, apex, d, beam, faces = geometry(lamp)
    radius = 1.5*lamp.radius
    far = d+radius
    cube = kind != 'narrow'
    guard = vr.GUARD if cube else 0
    tangent = 1. if cube else max(beam[3:5])
    distances = [distance(lamp.position,box) for box in bounds]
    candidates = []
    for i,(center,half) in enumerate(bounds):
        offset = tuple(v-p for v,p in zip(center,origin))
        direct = distances[i] < radius and (not beam or vr.overlaps(offset,half,*beam,far))
        candidates.append((i,offset,half,direct))

    def hits(face, interior):
        width = 1.+2*guard/interior
        frustum = (*face,width,width,max(.05,d+.01)) if cube else beam
        return {i for i,offset,half,_ in candidates if vr.overlaps(offset,half,*frustum,far)}

    direct = {i for i,_,_,ok in candidates if ok}
    protected = [hits(face,vr.CORE) for face in faces]
    dense = [hits(face,MIN_TILE-2*guard) for face in faces]
    requested = [not beam or bool(ids & direct) for ids in protected]
    ref = vr.poses(lamp,bounds)
    require(sum(map(len,protected)) == ref['caster_face_pairs'] and
            sum(map(bool,protected)) == ref['guarded_'+kind] and
            sum(bool(ids & direct) for ids in protected) == ref['beam_'+kind],
            'virtual replay face mismatch')
    limits = [support(radius,apex,far,tangent,n) for n in (vr.CORE,MIN_TILE-2*guard)]
    require(radius <= limits[0] <= limits[1] and math.isfinite(limits[1]),'bad envelope')
    for policy in POLICIES:
        row = Counter(lamps=1, faces=len(faces), known_pairs_tested=len(bounds))
        before, after = set(), set()
        for i in range(len(faces)):
            small = policy == POLICIES[2] or (policy == POLICIES[1] and not requested[i])
            ids = (dense if small else protected)[i]
            limit = limits[small]
            kept = {j for j in ids if distances[j] <= limit}
            require((ids & direct) <= kept,'lost a direct receiver')
            before.update(ids)
            after.update(kept)
            row.update(occupied_faces=bool(ids), emptied_faces=bool(ids and not kept),
                       visits=len(ids), outside_radius=sum(distances[j] > radius for j in ids),
                       rejected=len(ids-kept), rejected_extra_half_m=sum(
                           distances[j] > limit+.5 for j in ids))
        row.update(occupied_lamps=bool(before), emptied_lamps=bool(before and not after),
                   occupied_pairs=len(before), rejected_pairs=len(before-after))
        yield kind, policy, row


def census(s):
    # Same independent cold start as virtual_replay.pressures()['all_in_range'].
    _,points,*_ = vr.point_sets(s.lamps,s.eye,set(),set())
    rows = {policy:{k:Counter() for k in (*vr.KINDS,'all')} for policy in POLICIES}
    for lamp in s.lamps:
        if lamp.spot:
            if not lamp.nearby or math.dist(s.eye,lamp.position)-lamp.radius > vr.REACH:
                continue
        elif lamp.key not in points:
            continue
        for kind,policy,counts in evaluate(lamp,s.bounds):
            rows[policy][kind].update(counts)
            rows[policy]['all'].update(counts)
    return rows


def summary(samples):
    result = dict(world_samples=len(samples), known_bounds=sum(n for n,_,_ in samples),
                  unknown_bounds=sum(u for _,u,_ in samples))
    for policy in POLICIES:
        group = {}
        for kind in (*vr.KINDS,'all'):
            counts = Counter()
            for _,_,rows in samples:
                counts.update(rows[policy][kind])
            require(counts['rejected_extra_half_m'] <= counts['rejected'] <=
                    counts['outside_radius'] <= counts['visits'],'visit accounting')
            counts['rejected_percent'] = round(100*counts['rejected']/max(1,counts['visits']),3)
            group[kind] = dict(counts)
        result[policy] = group
    return result


def controls():
    shader = (VIEW/'app_settings/shaders/class1/deferred/shadowStochasticUtil.glsl').read_text(encoding='utf-8')
    fit = (VIEW/'llshadowcascadefit.h').read_text(encoding='utf-8')
    for key,value in [('RADIUS_MAX_M',METRES), ('KERNEL_MIN',FLOOR), ('KERNEL_TEXELS_MAX',CAP)]:
        match = re.search(r'#define ST_SPOT_'+key+r'\s+([\d.]+)\s',shader)
        require(match and float(match[1]) == value,'kernel assumption changed')
    for name in ('SEARCH','PCF'):
        disc = shader.split('const vec2 ST_SPOT_'+name+'_DISC')[1].split(');')[0]
        taps = re.findall(r'vec2\(([+-][\d.]+),\s*([+-][\d.]+)\)',disc)
        require(len(taps) == (12 if name == 'SEARCH' else 32) and
                max(math.hypot(float(x),float(y)) for x,y in taps) < 1., 'non-unit disc')
    require('SHADOW_BIAS_TEXELS = 1.0f;' in fit and 'SHADOW_NORMAL_OFFSET_TEXELS = 1.0f;' in fit
            and shader.count('0.025) * sin_theta * lit_g') == 2
            and shader.count('0.02) * term_g') == 2
            and 'ref = c.z - z_bias + clamp(g.x * dx + g.y * dy, -rp_max, 0.0);' in shader,
            'bias or offset changed')
    require(vr.PAD == .5 and vr.CORE == 512 and vr.GUARD >= CAP+2 and MIN_TILE > 2*vr.GUARD,
            'invalid size or guard')
    require(support(4.,8.,12.,.1,512) >= 8. and math.isinf(support(1.,0.,1.,1.,0)),
            'offset apex or unsupported projection')
    origin = (0.,0.,0.)
    require(distance(origin,None) == distance(origin,((math.nan,0.,0.),origin)) == 0.,
            'unknown was not retained')
    limit = support(6.,0.,6.,1.,512)
    lamp = vr.Lamp((1,1),True,origin,4.)
    # Three padded boxes straddle one diagonal. A naked radius would lose
    # the first too. Only the third is outside even the coarsest envelope.
    boxes = [((a+.5,a+.5,0.),(.5,.5,.5)) for a in ((limit+6.)/math.sqrt(8),4.6,5.6)]
    rows = [r for _,_,r in evaluate(lamp,boxes)]
    require(rows[0]['visits']==6 and rows[0]['outside_radius']==6 and rows[0]['rejected']==4
            and rows[-1]['rejected']==2 and rows[-1]['emptied_faces']==0,'guarded diagonal')
    # A single contributing guard texel can lie outside R. For a plane
    # normal parallel to the face axis the gradient is zero. Place a
    # blocker at a positive-weight corner of a saturated PCF tap. A
    # separate near blocker covering the left half of this footprint
    # can saturate the radius. This witness concerns a sample, not the
    # probability of an avatar occupying the last millimetres of its pad.
    radius, slope, kn = 3.75, .99, vr.CORE/2
    z = (radius-.001)/math.hypot(1.,slope)
    x = z*slope
    d = z - z/kn*slope/math.hypot(1.,slope)
    k = METRES*kn/d
    require(.008 < z/kn < SHIFT and FLOOR < k < CAP and x < d,'witness outside face')
    angle = math.tau*((52.9829189*(.5*.06711056+.5*.00583715))%1.)
    dx,dy = map(float,taps[29])
    u = kn*x/d-.5 + k*(dx*math.cos(angle)-dy*math.sin(angle))
    col = math.ceil(u)
    b = d/(1.+1.1/kn)
    radial = math.hypot(b,(col+.5)*b/kn)
    require(kn <= col < kn+vr.GUARD and u%1. > .5 and b < d/(1.+1./kn)
            and radius < radial < support(radius,0.,radius,1.,vr.CORE),'guard tap witness')
    return round(1000*(radial-radius),3)


def study(earlier,walk):
    witness_mm = controls()
    inputs = json.loads(vr.TARGET.read_bytes())['inputs']
    series = []
    for folder,expected in zip((earlier,walk), inputs, strict=True):
        chain = hashlib.sha256()
        samples = []
        for tick in range(6,18):
            s = vr.sample(folder/'packets'/f'{tick}.m1')
            require(s is not None,'missing world census')
            chain.update(bytes.fromhex(s.digest))
            samples.append((len(s.bounds),s.unknown,census(s)))
        require(expected == dict(world_samples=len(samples), census_digest_chain_sha256=chain.hexdigest()),
                'wrong census')
        series.append(samples)
    return dict(spdx='GPL-3.0-or-later', inputs=inputs,
                assumptions=dict(padding_m=vr.PAD, max_shift_m=SHIFT, kernel_m=METRES,
                                 kernel_floor_texels=FLOOR, kernel_cap_texels=CAP, guard=vr.GUARD,
                                 page_interior=vr.CORE, dense_total=MIN_TILE,
                                 guard_tap_radial_excess_lower_bound_mm=witness_mm),
                both=summary(series[0]+series[1]), earlier=summary(series[0]), walk=summary(series[1]),
                walk_last_nine=summary(series[1][-9:]),
                limits=[
                    'Cold all-in-range membership at 24 sparse world censuses. Count every known padded box irrespective of appearance. Unknowns are excluded from both numerator and denominator and must be retained live.',
                    'A pair means one avatar and lamp in one census. A visit means one such pair on a guarded face. Emptied refers only to known boxes. Counts predict no triangle, draw, timing or FPS reduction.',
                    'Uniform 512 repeats virtual replay. Requested pages protects all point faces and projector faces touched by a known box inside range and beam. Other faces use 64 total. Uniform 64 is a stress case. These are geometry scenarios, not observed placements.',
                    'Outside radius is an unsafe comparator. Rejected uses strict separation from the enlarged ball. Extra half m adds another radial reserve. Neither proves enclosure of every posed body, hair, garment or attachment by the recorded spatial extents.',
                    'Assume the same current pose, origin, range and tile geometry for lighting and shadowing. Exact arithmetic plus one spare texel is not a GPU error bound. Dynamic depth only. Coloured layers, stale copies and resampled tiles require independent treatment.',
                    'Real admission, prior-layer restoration, unknowns, bounds validity, and a full unfiltered reference draw are outside this model.'
                ])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('earlier',type=Path)
    parser.add_argument('walk',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    result = study(args.earlier,args.walk)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    require(result == json.loads(TARGET.read_bytes()),'caster replay drift')
    for period in ('both','earlier','walk','walk_last_nine'):
        group = result[period]
        print(period,group['known_bounds'],group['unknown_bounds'])
        for policy in POLICIES:
            print(policy,group[policy]['all'])
