# SPDX-License-Identifier: GPL-3.0-or-later
"""Isolate point shadow depth rejection and edge quantization on a level floor."""
import argparse
import json
import re
from pathlib import Path

import numpy as np

from point_quality import (EMITTER, FLOAT, GUARD, H, NEAR, SHADERS, SIZES, Study,
                           VIEW, W, plane_depth)
from replay import require, sha

TARGET = Path(__file__).resolve().parents[1]/'evidence'/'point-gap.json'
UTILITY = SHADERS/'shadowStochasticUtil.glsl'
FIT = VIEW/'llshadowcascadefit.h'
HEIGHT, FAR = 4., 12.
EDGE_GAP = .300
ROTATIONS = 64
# Trace the same world-space line at different screen rows for PCF rotations.
X = np.arange(-384, 385)/128
# Two pitches with steps either side of both half-integer coverage boundaries.
PHASES = np.arange(-15, 16, 2)/16


def depth(d):
    """Conventional projected depth of a perpendicular plane at distance d."""
    return FAR*(d-NEAR)/((FAR-NEAR)*d)


def controls():
    """Pin the assumptions behind the predicted thresholds without opening GL."""
    fit = FIT.read_text(encoding='utf-8')
    util = UTILITY.read_text(encoding='utf-8')
    require(re.search(r'constexpr float SHADOW_BIAS_TEXELS = 1\.0f;', fit),
            'revisit one-texel bias prediction')
    require(re.search(r'#define ST_SPOT_KERNEL_MIN\s+1\.4\s', util),
            'revisit minimum kernel radius')
    require(len(X) <= W and ROTATIONS <= H and GUARD == 16, 'fixture dimensions')
    ideal = np.clip(X+.5, 0., 1.)
    require(np.allclose(crossings(ideal), [-.4, 0., .4]), 'edge interpolation')
    for n in SIZES:
        interior = n-2*GUARD
        require(n%2 == 0 and interior >= 32, 'unsupported guarded width')
        # All rays and their taps stay in the central -Z face. In particular
        # the 64-wide case uses only 32 samples over a 90 degree field.
        pitch = 2*HEIGHT/interior
        require(abs(X).max()*pitch < HEIGHT/2, 'off-axis edge')
        require(EDGE_GAP*1000 > cutoff(n), 'edge hidden by depth rejection')
        require(np.all(plane_depth(HEIGHT, FAR, n)[0] == np.float32(depth(HEIGHT))),
                'downward face depth')
        bias = NEAR*FAR/(FAR-NEAR)*pitch/HEIGHT**2
        for gap in sweep(n):
            # Check the prediction independently by projecting the blocker
            # through the conventional finite near/far projection.
            stored = float(np.float32(depth(HEIGHT-gap/1000)))
            require((stored < depth(HEIGHT)-bias) == (gap > cutoff(n)), 'bias prediction')
            require((stored < depth(HEIGHT-.001)) == (gap > 1.), '1 mm exclusion')
        steps = [column(n, phase)-n//2 for phase in PHASES]
        require(steps == [-1]*4+[0]*8+[1]*4, 'centre coverage')


def cutoff(n):
    # z(d) = c0 - c1/d. At normal incidence the gradient and normal offset
    # vanish. z(D-h) < z(D) - 2*c1/(interior*D) iff h > 2*D/(interior+2).
    return 2000*HEIGHT/(n-2*GUARD+2)


def sweep(n):
    # Avoid equality at either cut. D32F rounding can move the tie.
    return sorted({0., .5, 1.5, 2., 10., 20., 50., 100., 150., 200., 250., 300.,
                   round(cutoff(n)-.25, 6), round(cutoff(n)+.25, 6)})


def column(n, phase):
    # Project the half-plane into the map independently of the lookup.
    # The edge at x=phase*pitch on the floor is proportionally closer to
    # the centre at the blocker. Centre rays exactly on an edge are clear.
    blocker = HEIGHT-EDGE_GAP
    x = phase*(2*HEIGHT/(n-2*GUARD))*blocker/HEIGHT
    centres = blocker*(2*np.arange(n)+1-n)/(n-2*GUARD)
    return int(np.searchsorted(centres, x))


def receivers(gpu, x):
    packed = np.zeros((H, W, 4), np.float32)
    line = packed[:ROTATIONS, :len(x)]
    line[..., 0] = x
    line[..., 2:] = -HEIGHT, 1
    gpu.upload(gpu.positions, 0, 0, 0, W, H, 0x1908, FLOAT, packed.ctypes.data)


def visibility(gpu, maps, width, plane):
    data = gpu.visibility((0., 0., 0.), FAR, maps, plane=plane)
    valid = data[:ROTATIONS, :width]
    require(np.all(data[ROTATIONS:] == -1) and np.all(data[:ROTATIONS, width:] == -1),
            'invalid receiver contributed')
    require(valid.min() >= 0 and valid.max() <= 1.00001, 'visibility out of range')
    return valid


def gaps(gpu, n, floor):
    receivers(gpu, np.array([0.]))
    maps = floor.copy()
    rows = []
    for gap in sweep(n):
        maps[0].fill(depth(HEIGHT-gap/1000))
        row = dict(gap_mm=gap)
        for plane, name, threshold in ((False, 'viewer', cutoff(n)), (True, 'plane', 1.)):
            lit = visibility(gpu, maps, 1, plane)
            require(np.max(abs(lit-float(gap <= threshold))) < 1e-5,
                    f'{name} width {n} gap {gap} mm, visibility {lit.min()} to {lit.max()}')
            row[name+'_blocked'] = bool(lit.mean() < .5)
        rows.append(row)
    return rows


def crossings(profile):
    """10, 50 and 90 percent visibility along X, measured in floor pitches."""
    result = []
    for level in (.1, .5, .9):
        hits = np.flatnonzero(np.diff(profile >= level))
        require(len(hits) == 1, f'ambiguous {level} crossing on mean profile')
        i = hits[0]
        result.append(float(np.interp(level, profile[i:i+2], X[i:i+2])))
    return result


def edge(gpu, n, floor):
    # Keep the gap above every bias threshold to isolate spatial coverage.
    pitch = 2*HEIGHT/(n-2*GUARD)
    receivers(gpu, X*pitch)
    maps = floor.copy()
    blocker = depth(HEIGHT-EDGE_GAP)
    columns = [column(n, p) for p in PHASES]
    result = {}
    for plane, name in ((False, 'viewer'), (True, 'plane')):
        # Only three distinct maps exist over these sixteen physical edges.
        # Identical depths and receiver positions imply identical visibility.
        centres, widths = {}, []
        for col in sorted(set(columns)):
            maps[0, :, :col] = blocker
            maps[0, :, col:] = floor[0, :, col:]
            values = visibility(gpu, maps, len(X), plane)
            require(values[:, 0].max() < 1e-5 and values[:, -1].min() > .99999,
                    'incomplete edge coverage')
            step = col-n//2
            if plane:
                require(np.max(abs(values-np.clip(X-step+.5, 0., 1.))) < 1e-4,
                        'bilinear edge disagrees with four comparisons')
            left, centre, right = crossings(values.mean(axis=0, dtype=np.float64))
            require(abs(centre-step) < .1, 'sampled half-plane misplaced')
            centres[col] = centre
            widths.append(right-left)
        predicted = np.array([centres[col] for col in columns])
        errors = abs(predicted-PHASES)
        mm = 1000*pitch
        result[name] = dict(
            centre_mm=[round(v, 5) for v in predicted*mm],
            mean_abs_centre_error_mm=round(float(errors.mean()*mm), 5),
            max_abs_centre_error_mm=round(float(errors.max()*mm), 5),
            max_centre_step_mm=round(float(abs(np.diff(predicted)).max()*mm), 5),
            mean_10_90_width_mm=round(float(np.mean(widths)*mm), 5))
    return result


def study():
    results = []
    with Study(max(SIZES), max(SIZES)) as gpu:
        for n in SIZES:
            floor = plane_depth(HEIGHT, FAR, n)
            pitch_mm = 2000*HEIGHT/(n-2*GUARD)
            results.append(dict(width=n, interior=n-2*GUARD, pitch_mm=round(pitch_mm, 6),
                                minimum_kernel_radius_mm=round(1.4*pitch_mm, 6),
                                predicted_viewer_cutoff_mm=round(cutoff(n), 6),
                                sweep=gaps(gpu, n, floor), edge=edge(gpu, n, floor)))
    return dict(spdx='GPL-3.0-or-later', **gpu.info, filter_sha256=sha(UTILITY.read_bytes()),
                normal_sha256=sha((SHADERS/'shadowUtil.glsl').read_bytes()),
                fit_sha256=sha(FIT.read_bytes()), guard=GUARD, lamp_height_m=HEIGHT,
                near_m=NEAR, far_m=FAR, emitter_m=EMITTER, edge_gap_m=EDGE_GAP,
                edge_phases_texels=PHASES.tolist(), samples_per_line=len(X), rows=ROTATIONS,
                method=[
                    'Analytic conventional D32F depths on the downward face. Lamp at the origin. All receivers lie on the z=-4 m floor. Use the existing viewer cube utility and the Slang hard receiver-plane lookup on identical depths.',
                    'At normal incidence test a fully covering opaque blocker against the one-texel viewer bias and the 1 mm plane exclusion. Require agreement at all gaps including 0.25 mm either side of the predicted viewer threshold. Zero gap is the floor itself.',
                    'Move an opaque half-plane in 1/8 pitch steps projected onto the floor. Sample at texel centres. Evaluate each distinct depth map once. Average identical receiver lines over 64 screen rows to vary filter rotation. Interpolate crossings at 1/128 pitch spacing.',
                    'Centre is the 50 percent crossing. Report absolute errors against the projected centre ray across 16 phases and average 10 to 90 percent width across the three distinct maps. Minimum kernel radius is theoretical sampling support.'
                ], limits=[
                    'Synthetic opaque probes without screen-space contact occlusion, tint, fade or light weighting. No measured live allocation, rendered venue, avatar, animation or timing.',
                    'The hard reference tests placement. It does not specify the physically correct penumbra of a finite emitter.'
                ], results=results)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--cpu-only', action='store_true', help='check analytic controls without GL')
    mode.add_argument('--record', action='store_true')
    mode.add_argument('--verify', action='store_true', help='compare exact results on recorded host')
    args = parser.parse_args()
    controls()
    if args.cpu_only:
        print('CPU controls passed', [(n, round(cutoff(n), 3)) for n in SIZES])
    else:
        result = study()
        if args.record:
            TARGET.write_text(json.dumps(result, indent=2, allow_nan=False)+'\n',
                              encoding='utf-8', newline='\n')
        if args.verify:
            require(result == json.loads(TARGET.read_bytes()), 'point gap evidence differs')
        for row in result['results']:
            print(row['width'], row['predicted_viewer_cutoff_mm'], row['edge']['viewer'])
