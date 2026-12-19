# SPDX-License-Identifier: GPL-3.0-or-later
"""Test observed adjacent tile sizes on an analytic wall with the viewer GL filter."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
from unittest.mock import patch

import numpy as np

from light_layouts import layouts, OPPOSITE, width_ratio
import projector_test as p
from replay import require

TARGET = Path(__file__).resolve().parents[1]/'evidence/venue-seam.json'
# 64px guarded tiles have only 32 interior texels. Integrate over a taller
# wall so both ends of a blurred transition reach the asymptotes.
HEIGHT = 2048


def observed(data):
    counts = Counter()
    displays = 0
    for displays,_,_,lamps in layouts(data):
        for (point,_),(_,_,sizes) in lamps.items():
            for a,x in sizes.items():
                for b,y in sizes.items():
                    if a<b and OPPOSITE[a]!=b:
                        counts[min(x,y),max(x,y),'point' if point else 'spot'] += 1
    pairs = sorted(set((a,b) for a,b,_ in counts))
    require(pairs and all(2*p.GUARD<a<=b<=p.SIDE for a,b in pairs),'unsupported pair')
    return displays,[dict(coarse=a,fine=b,ratio=width_ratio(a,b),spot=counts[a,b,'spot'],point=counts[a,b,'point'])
                     for a,b in pairs]


def beam(x):
    # Same neutral cookie, distance and axial edge factor checked against the
    # actual projection helper on every wall pixel by projector_test.render.
    edge = .25*min(1.,2.*(4.+.0125-p.DIST)/13.475)
    return float(np.clip((.5-x/(8*p.T))/edge,0.,1.))**2


def distribution(a):
    return [round(float(x),7) for x in np.percentile(a,[50,95,100])]


def measure(render,front,side):
    errors,jumps,weighted,integrated = [],[],[],[]
    for mm in p.OFFSETS_MM:
        dx,pixels = render('cube',front,side,mm*.001)
        left,right = pixels[:,:,1],pixels[:,:,2]
        require(np.max(abs(pixels[0,:,1:3]))<1.e-5 and np.min(pixels[-1,:,1:3])>.999,
                'truncated wall transition')
        errors.append(dx)
        difference = left-right
        jumps.append(float(abs(difference).max()))
        weighted.append(float(abs(beam(3.99999)*left-beam(4.00001)*right).max()))
        integrated.append(float(abs(difference.sum(axis=0,dtype=np.float64)).max()*p.STEP*1000))
    return dict(front=front,side=side,ratio=width_ratio(front,side),
                edge_rms_mm=round(float(np.sqrt(np.mean(np.square(errors)))),5),
                integrated_seam_mm=distribution(integrated),visibility_jump=distribution(jumps),
                cone_weighted_jump=distribution(weighted))


def missing(render):
    rows = []
    for front,side in [(256,256),(0,256),(256,0),(256,256)]:
        pixels = render('solid',front,side)
        expected = np.array([front==0,side==0],float)
        require(np.max(abs(pixels[:,:,1:3]-expected))<1.e-5,'unexpected seam fallback')
        # Check the whole lit swath on both sides, including pixels well
        # inside the cone. The far right of the wall is outside the cone.
        wall = pixels[:,:,0]
        require(np.max(abs(wall[:,:p.W//2]-expected[0]))<1.e-5 and
                np.max(abs(wall[:,p.W//2:]-expected[1]))<1.e-5,'unexpected wall fallback')
        leak = float((pixels[:,:,3]*wall).max())
        require((leak>0)==(min(front,side)==0),'missing-face control')
        rows.append(dict(front=front,side=side,seam_visibility=pixels[0,0,1:3].tolist(),
                         peak_wall_cone_weighted_leak=round(leak,7)))
    require(rows[0]==rows[-1],'blocked control failed to recover')
    return rows


def comparisons(rows):
    equal = {r['front']:r for r in rows if r['front']==r['side']}
    result = []
    for ratio in sorted({r['ratio'] for r in rows if r['ratio']>1}):
        mixed = [r for r in rows if r['ratio']==ratio]
        larger,between = 0,0
        for r in mixed:
            a,b = sorted((r['front'],r['side']))
            larger += r['visibility_jump'][0]>max(equal[k]['visibility_jump'][0] for k in (a,b))
            between += equal[b]['edge_rms_mm']<r['edge_rms_mm']<equal[a]['edge_rms_mm']
        peaks = [r['visibility_jump'][0] for r in mixed]
        result.append(dict(ratio=ratio,ordered_pairs=len(mixed),median_jump_range=[min(peaks),max(peaks)],
                           median_jump_above_both_equal_controls=larger,rms_between_equal_controls=between))
    return result


def run(data):
    displays,pairs = observed(data)
    def study(render,ctx,errors):
        omitted = missing(render)
        tested = sorted({pair for r in pairs for a,b in [(r['coarse'],r['fine'])]
                         for pair in [(a,b),(b,a),(a,a),(b,b)]})
        rows = [measure(render,a,b) for a,b in tested]
        return dict(spdx='GPL-3.0-or-later',device=ctx['get_string'](0x1F01).decode(),
                    gl=ctx['get_string'](0x1F02).decode(),oracle=p.ORACLE,
                    filter_sha256=hashlib.sha256((p.SHADERS/'shadowStochasticUtil.glsl').read_bytes()).hexdigest(),
                    layouts_sha256=hashlib.sha256(data).hexdigest(),displays=displays,adjacent_pairs=pairs,
                    controls=omitted,comparisons=comparisons(rows),offsets_mm=list(p.OFFSETS_MM),guard=p.GUARD,slope=p.SLOPE,
                    wall_height_px=HEIGHT,step_m=p.STEP,emitter_m=.0023,
                    square_projector_fov=p.FOV,wall_distance_m=4,blocker_distance_m=2,
                    probe_separation_m=.00002,cone_at_probes=[beam(3.99999),beam(4.00001)],
                    cone_control_max_error=max(errors),measurements=rows,
                    method=[
                        'Each same-lamp adjacent face pair counts once per display. Opposite faces are excluded. Test both orders and each equal-size control on a synthetic front/right seam.',
                        'Triples are median, p95 and maximum across nine blocker offsets. Jump is the largest absolute difference across paired wall receivers with identical filter rotation.',
                        'Comparisons count ordered size pairs, unweighted by frequency. The taller fixture wall avoids truncating coarse transitions and changes the sampled screen-space rotation sequence.',
                        'Integrated seam uses the maximum absolute difference in Y-integrated edge position across rotations. Edge RMS is relative to the analytic half-plane over the central 500 mm of wall.',
                        'Cone-weighted jumps multiply each visibility by its own linear white projector weight. The projection formula is checked against the actual helper across every wall pixel.',
                        'Solid controls start fully blocked, drop the front and then side tile, and restore both. Peak leak is measured across the wall, including the emitting cone interior.'],
                    limits=[
                        'Size pairs come from recorded layouts. Geometry, cookie, orientation, blocker and missing tiles are controlled inputs. No in-world pixel attribution or claim of missing illuminated faces.',
                        'The cone factor applies only to the fixture projector. Point lights have no projector cone. No material response, transmission, contact occluder, normal offset, range attenuation or tone mapping.',
                        'OpenGL 4.6 core fixture on Windows. The viewer cube filter is an extension beyond the Firestorm projection helpers.'])
    with patch('sys.argv',['gl_test_context.py']):
        return p.run(study,height=HEIGHT)


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('layouts',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    result = run(args.layouts.read_bytes())
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(result['controls'])
    for row in result['measurements']:
        print(row['front'],row['side'],row['edge_rms_mm'],row['visibility_jump'],row['cone_weighted_jump'])
