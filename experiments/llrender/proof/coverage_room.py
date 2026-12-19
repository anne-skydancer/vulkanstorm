# SPDX-License-Identifier: GPL-3.0-or-later
"""Reconstruct the recorded opaque floor scenes for independent coverage tests."""
import argparse
from dataclasses import dataclass
import json
from pathlib import Path

import split_floor as sf
import numpy as np
import point_quality as pq
import point_virtual as pv
from replay import require

SIDE, CORE = sf.SIDE, sf.CORE


@dataclass
class Light:
    faces: np.ndarray    # tr.Replay origin/near, right, up, front/far
    height: float
    points: np.ndarray   # (x, y, biased reversed depth, face) in valid mask order
    slopes: np.ndarray   # per face, reversed depth change per texel
    z0: np.ndarray       # per face, depth at centre of texel (0,0)
    valid: np.ndarray
    edge: np.ndarray
    blocked: np.ndarray
    disk: np.ndarray


@dataclass
class Scene:
    tick: int
    v: np.ndarray        # camera-relative XY, floor-relative Z
    indices: np.ndarray
    mask: np.ndarray     # lower-left origin, visible recovered floor
    lights: list[Light]
    origin: np.ndarray   # camera XY and ground Z for assembling independent casters


class IndexedStudy(pq.Study):
    def prepare(self, parts, *, share=False):
        # Keep each recovered part's original index order and vertex sharing.
        # Distinct instances have distinct transforms even on a stream hit.
        offsets = np.cumsum([0]+[len(p.vertices) for p in parts], dtype=np.uint64)
        require(offsets[-1] < 2**32, 'too many room vertices')
        self.xyz = np.concatenate([pq.skin(p) for p in parts])
        indices = np.concatenate([p.indices+np.uint32(start) for p, start in zip(parts, offsets[:-1])])
        self.tri = np.ascontiguousarray(indices.reshape(-1, 3), dtype='u4')
        return super().prepare(parts, share=share)


def projection(centre, far, delta):
    height = float(centre[2])
    require(np.isfinite(far) and far > pq.NEAR and .001 < height < far, 'invalid lamp range')
    front, left, up = np.array(pq.FACES).transpose(1, 0, 2)
    right = -left
    faces = np.zeros((6, 4, 4), dtype='f4')
    faces[:, 0, :3], faces[:, 0, 3] = centre, pq.NEAR
    faces[:, 1, :3] = right*(CORE/SIDE)
    faces[:, 2, :3] = up*(CORE/SIDE)
    faces[:, 3, :3], faces[:, 3, 3] = front, far

    # A pixel ray has axial distance one. Intersect it with the horizontal
    # floor raised 1 mm, then substitute its reciprocal distance into D32F.
    # Preserve the affine extrapolation even on faces looking above the floor.
    k = pq.NEAR/(far-pq.NEAR)
    scale = -k*far/(height-.001)
    vertical = np.column_stack((right[:, 2], up[:, 2]))
    slopes = scale*vertical*(2/CORE)
    z0 = scale*front[:, 2] - k - slopes.sum(axis=1)*((SIDE-1)*.5)
    points, reference = sf.project(delta, height, far)
    face = points[:, 3].astype(int)
    slopes, z0 = slopes.astype('f4'), z0.astype('f4')
    require(np.array_equal(slopes[face], reference), 'receiver plane orientation changed')
    affine = z0[face] + np.einsum('ij,ij->i', slopes[face], points[:, :2])
    require(np.allclose(affine, points[:, 2], rtol=0, atol=1e-7), 'incorrect plane intercept')
    # Independently check the packed axes, including guard scale and Y sign.
    xyw = np.einsum('ijk,ik->ij', faces[face, 1:, :3], delta)
    xy = ((xyw[:, :2]/xyw[:, 2, None]+1)*SIDE-1)*.5
    require(np.allclose(xy, points[:, :2], rtol=0, atol=5e-5), 'guarded projection drift')
    return faces, height, points, slopes, z0


def recover(folder, ref):
    tick = ref['tick']
    with IndexedStudy(pq.W, pq.W) as gpu:
        camera, floor, mesh, mask, receivers, lamps = pv.load_scene(gpu, folder, ref)
        origin = np.array([*camera.eye[:2], floor], dtype=float)
        indices = gpu.tri
        require(len(indices) == ref['triangles'] and np.array_equal(gpu.xyz[indices], mesh),
                'indexed geometry differs from ray reference')
        v = np.ascontiguousarray(gpu.xyz-origin, dtype='f4')
    require(mask.shape == (pq.H, pq.W) and mask.dtype == bool and np.isfinite(v).all()
            and np.allclose(receivers[:, 2], floor, rtol=0, atol=1e-10), 'invalid recovered floor')
    truth = pq.point_rays.blocked(mesh, [p for p, _, _ in lamps], receivers)
    lights = []
    for j, (lamp, far, valid) in enumerate(lamps):
        blocked = np.zeros_like(mask)
        blocked[mask] = truth[j]
        edge = pq.boundary(valid, blocked)
        with np.load(folder/'point-virtual'/f'{tick}-{j}.npz') as prev:
            require(all(np.array_equal(prev[key], value) for key, value in
                        [('valid', valid), ('edge', edge), ('blocked', blocked)]), 'room reference changed')
            disk = prev['disk']
        require(disk.shape == mask.shape and disk.dtype == np.float32 and (disk >= 0).all()
                and (disk <= 1).all() and np.equal(disk*64, np.rint(disk*64)).all(), 'invalid disk reference')
        args = projection(lamp-origin, far, receivers[valid[mask]]-lamp)
        lights.append(Light(*args, valid, edge, blocked, disk))
    require(sum(len(l.points) for l in lights) == ref['pairs']
            and sum(l.edge.sum() for l in lights) == ref['edge_band']
            and sum(l.blocked[l.valid].sum() for l in lights) == ref['blocked'], 'floor coverage drift')
    return Scene(tick, v, indices, mask, lights, origin)


def scenes(folder):
    """Yield each scene with its Study closed. Close the consumer renderer before advancing."""
    source = json.loads(pq.TARGET.read_bytes())
    virtual = json.loads(pv.TARGET.read_bytes())
    require(tuple(s['tick'] for s in source['samples']) == pq.TICKS and
            (SIDE, CORE, pq.GUARD, pq.NEAR) == (544, 512, 16, .05), 'unexpected floor corpus or projection')
    require(virtual['disk_samples'] == pv.SAMPLES == 64 and virtual['radius_m'] == pq.EMITTER
            and virtual['pairs'] == source['pairs'], 'disk corpus changed')
    for ref, recorded in zip(source['samples'], virtual['samples'], strict=True):
        require(all(ref[key] == recorded[key] for key in ('tick', 'geometry_sha256', 'census_sha256')),
                'mismatched room records')
        yield recover(Path(folder), ref)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path, help='room directory containing packets and point-virtual')
    for scene in scenes(parser.parse_args().folder):
        print(scene.tick, len(scene.indices), 'triangles,', len(scene.lights), 'lamps,',
              sum(len(light.points) for light in scene.lights), 'receiver pairs', flush=True)
