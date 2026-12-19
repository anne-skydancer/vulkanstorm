# SPDX-License-Identifier: GPL-3.0-or-later
"""Analytic receiver and blocker controls for the dense Slang point lookup."""
import json

import numpy as np

from point_virtual_gpu import Virtual, dense, FACES, FLOAT, GUARD, SIDE, W, H, EMITTER, NEAR, Z
from point_quality import X, Y
from replay import require

FAR = 12.
DEPTH = 4.
EXTENT = SIDE+2*GUARD


def upload(gpu, normal=Z, plane=-DEPTH, blocker=None, covers=None):
    """Analytic plane n.p = plane. Optional horizontal blocker at z = -blocker.

    The lamp is at the origin. Each guard texel extends its own face's
    projection. Sample the true planes here independently of the shader.
    """
    s = (2*(np.arange(EXTENT)-GUARD)+1)/SIDE-1
    for face, (look, left, up) in enumerate(FACES):
        def component(axis):
            return (look@axis)-(left@axis)*s[None, :]+(up@axis)*s[:, None]

        inv = component(normal)/plane
        if blocker is not None:
            front = -component(Z)/blocker
            if np.any(front > 0):
                # Positive axial distance only. Every centre has a nonzero
                # Z component because the grid has even width.
                hit = covers(component(X)/front, component(Y)/front)
                inv = np.where(hit & (front > inv), front, inv)
        depth = NEAR*(FAR*inv-1)/(FAR-NEAR)
        depth = np.ascontiguousarray(np.where((depth > 0) & (depth <= 1), depth, 0), np.float32)
        gpu.upload(gpu.atlas, 0, *dense(face), EXTENT, EXTENT, 0x1902, FLOAT, depth.ctypes.data)


def probe(gpu, xyz, radius=EMITTER, normal=Z):
    flat = xyz.reshape(-1, 3)
    require(len(flat) <= W*H and np.max(np.linalg.norm(flat, axis=1)) < FAR, 'probe out of range')
    packed = np.zeros((W*H, 4), np.float32)
    packed[:len(flat), :3] = flat
    packed[:len(flat), 3] = 1
    gpu.upload(gpu.positions, 0, 0, 0, W, H, 0x1908, FLOAT, packed.ctypes.data)
    gpu.configure((0., 0., 0.), FAR, radius, normal)
    values = gpu.shade().reshape(-1, 4)
    require(np.all(values[len(flat):] == -1), 'invalid receivers contributed')
    out = values[:len(flat)]
    require(np.all(out[:, 2] == 1) and np.all(out[:, :2] >= 0), 'missing dense sample')
    return out.reshape(*xyz.shape[:-1], 4)


def tilted(gpu):
    # One tilted plane reaches all six faces. Repeat with a parallel copy
    # shifted two millimetres towards the lamp, beyond the 1 mm exclusion.
    a = np.array([.9, -.68, 1.])
    normal = a/np.linalg.norm(a)
    plane = -1.25/np.linalg.norm(a)
    x, y = np.meshgrid(np.linspace(-4, 4, W), np.linspace(-4, 4, H))
    xyz = np.stack((x, y, -1.25-a[0]*x-a[1]*y), axis=-1)
    faces = np.argmax(abs(xyz), axis=2)
    dirs = faces+3*(np.take_along_axis(xyz, faces[..., None], axis=2)[..., 0] > 0)
    require(len(np.unique(dirs)) == 6, 'tilt missed a face')
    errors = []
    for delta, expected in ((0., 1.), (.002, 0.)):
        upload(gpu, normal, plane+delta)
        out = probe(gpu, xyz, normal=normal)
        errors.append(float(np.max(abs(out[..., :2]-expected))))
    require(max(errors) < 1e-5, 'tilted receiver or parallel blocker')
    return dict(samples_each=W*H, faces=6, normal=normal.tolist(), offset_m=plane,
                self_max_error=errors[0], blocker_2mm_max_error=errors[1])


def thin(gpu):
    # One column at the blocker. Track its centre and both neighbouring
    # columns at the receiver. Also put a half-width strip between samples.
    blocker = 2.
    pitch = 2*blocker/SIDE
    x, y = np.meshgrid(np.array([-.5, .5, 1.5])*2*DEPTH/SIDE, np.linspace(-2, 2, 513))
    xyz = np.stack((x, y, np.full_like(x, -DEPTH)), axis=-1)
    upload(gpu, blocker=blocker, covers=lambda x, y: (x >= 0) & (x < pitch))
    out = probe(gpu, xyz, 0.)
    expected = np.array([1., 0., 1.])
    error = float(abs(out[..., :2]-expected[None, :, None]).max())
    require(error < 1e-5, 'one-texel blocker or neighbours lost')
    upload(gpu, blocker=blocker, covers=lambda x, y: abs(x) < pitch/4)
    xyz[:, 1, 0] = 0.
    missed = int((probe(gpu, xyz[:, 1], 0.)[:, 0] >= .5).sum())
    return dict(rows=len(y), blocker_m=blocker, one_texel_mm=pitch*1000,
                one_texel_max_error=error, half_texel_between_centres_missed=missed)


def disk_edge(x, blocker, y=0., slope=0., bias=0.):
    # Edge Q.x - slope*Q.y = bias at z=-B. For receiver P=(x,y,-D) and
    # disk sample S, the intersection lies on that edge exactly when
    # (D-B)*(S.x-slope*S.y) + (x-slope*y-bias)*S.z = D*bias-B*(x-slope*y).
    # Project onto the disk perpendicular to P and integrate its clear area.
    u = x-slope*y
    v = DEPTH*bias-blocker*u
    length = np.sqrt((DEPTH-blocker)**2*(1+slope**2)+(u-bias)**2-v*v/(DEPTH**2+x*x+y*y))
    cut = np.clip(v/(EMITTER*length), -1., 1.)
    return (np.arccos(cut)-cut*np.sqrt(1-cut*cut))/np.pi


def width_mm(x, values):
    # Require a single crossing at each level, then interpolate in world X.
    edges = []
    for level in (.1, .9):
        cross = np.flatnonzero(np.diff(values >= level))
        require(len(cross) == 1, 'ambiguous penumbra width')
        i = cross[0]
        edges.append(np.interp(level, values[i:i+2], x[i:i+2]))
    return float((edges[1]-edges[0])*1000)


def contact(gpu):
    x = np.linspace(-.032, .032, 641)
    fine = np.linspace(-.032, .032, 64001)  # 1 micrometre steps for the analytic width
    xyz = np.stack((x, x*0, np.full_like(x, -DEPTH)), axis=-1)
    rows = []
    for b in (3.9, 2., 1.):
        upload(gpu, blocker=b, covers=lambda x, y: x < 0)
        out = probe(gpu, xyz)
        hard, soft = out[:, 0], out[:, 1]
        require(np.max(out[:, 3]) == 0, 'disk taps capped')
        reference = disk_edge(x, b)
        delta = soft-reference
        rows.append(dict(blocker_m=b, receiver_gap_m=round(DEPTH-b, 3),
                         hard_width_mm=width_mm(x, hard), soft_width_mm=width_mm(x, soft),
                         disk_width_mm=width_mm(fine, disk_edge(fine, b)),
                         disk_rms=float(np.sqrt(np.mean(delta**2))),
                         disk_peak=float(np.max(abs(delta)))))
    # A bilinear tap across an aligned step spans 0.8 texel from 10% to
    # 90%. The near-contact disk is much narrower than that sampling limit.
    pitch = 2000*DEPTH/SIDE
    require(all(abs(r['hard_width_mm']-.8*pitch) < .01 for r in rows), 'hard edge width')
    require(rows[0]['soft_width_mm'] < rows[1]['soft_width_mm'] < rows[2]['soft_width_mm'],
            'lost contact hardening')
    require(rows[0]['soft_width_mm'] < pitch and rows[0]['disk_rms'] < .11, 'contact spread')
    for r in rows[1:]:
        require(abs(r['soft_width_mm']-r['disk_width_mm']) < .5*pitch and r['disk_rms'] < .025
                and r['disk_peak'] < .08, 'separated blocker disk mismatch')
    return dict(samples=len(x), interval_mm=[-32, 32], width_percent=[10, 90], rows=rows)


def seams(gpu):
    # Four side faces meet -Z at a 45 degree angle. A single horizontal
    # blocker crosses each seam, first aligned and then oblique to its grid.
    t = np.linspace(-.04, .04, 801)
    delta = .00001
    rows = []
    for slope, bias in ((0., 0.), (.375, -.001), (.375, 0.), (.375, .001),
                        (.375, .6), (.375, 1.65)):
        a, b = np.meshgrid([DEPTH-delta, DEPTH+delta], t+2*bias)
        z = np.full_like(a, -DEPTH)
        xyz = np.array([np.stack((x, y, z), axis=-1)
                        for x, y in ((a, b), (-a, b), (b, a), (b, -a))])
        def covers(x, y):
            along_x = abs(x) > abs(y)
            along = np.maximum(abs(x), abs(y))
            return np.where(along_x, y, x) < slope*(along-2.)+bias
        upload(gpu, blocker=2., covers=covers)
        out = probe(gpu, xyz)
        require(float(out[:, 0, :, :2].max()) < 1e-5 and float(out[:, -1, :, :2].min()) > .99999,
                'seam control missing transition')
        jumps = abs(out[:, :, 0, :2]-out[:, :, 1, :2]).astype(float)
        require(np.max(out[..., 3]) == 0, 'seam unexpectedly capped')
        # In these small neighbourhoods all rays use the same local edge.
        # Folding the four seams into (transverse, axial) preserves disk area.
        ref = disk_edge(b, 2., a, slope, bias-2*slope)
        analytic = abs(ref[:, 0]-ref[:, 1])
        excess = jumps[..., 1]-analytic
        peak = float(jumps[..., 1].max())
        require(analytic.max() < .001, 'physical edge changes too quickly across probes')
        # Require continuity away from the face midpoint as well. A
        # dominant-face switch alone can jump by over 0.2 off-axis.
        require(peak < .003 and jumps[..., 0].max() < .003, 'cube seam regression')
        rows.append(dict(slope=slope, offset_mm=bias*1000,
                         hard_peak=round(float(jumps[..., 0].max()), 7), soft_peak=round(peak, 7),
                         soft_rms=round(float(np.sqrt(np.mean(jumps[..., 1]**2))), 7),
                         disk_peak=round(float(analytic.max()), 7),
                         soft_excess_over_one_percent=int((excess > .01).sum())))
    return dict(pairs_each=4*len(t), separation_mm=2*delta*1000, rows=rows)


def checks(gpu):
    """Run before scene uploads. Keep the synthetic resolves out of timings."""
    times = gpu.timings['resolve_gpu_ms']
    start = len(times)
    try:
        return dict(side=SIDE, guard=GUARD, radius_m=EMITTER, receiver_m=DEPTH,
                    tilted=tilted(gpu), thin=thin(gpu), contact=contact(gpu), seams=seams(gpu))
    finally:
        del times[start:]


if __name__ == '__main__':
    with Virtual(EXTENT, EXTENT) as gpu:
        print(json.dumps(checks(gpu), indent=2, allow_nan=False))
