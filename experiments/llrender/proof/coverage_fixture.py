# SPDX-License-Identifier: GPL-3.0-or-later
"""Two views of one stationary articulated caster. CPU ground truth, bottom row first."""
from types import SimpleNamespace

import numpy as np

import point_area
import point_quality as pq
import point_rays
import split_floor as sf
from replay import require

W, H = 500, 360
LAMP = np.array([-9., .5, 8.])
FAR = 32.
RADIUS, SAMPLES = pq.EMITTER, 64


def unit(v):
    return v / np.linalg.norm(v, axis=-1, keepdims=True)


def figure():
    """Closed solids. Measurements in metres, Z up. Only the figure casts."""
    vertices, triangles, shades = [], [], []

    def shell(rings, shade):
        # Collapse pole rings to single vertices so there are no zero-area
        # triangles at joints, fingertips or at the floor under the shoes.
        n = rings.shape[1]
        base = len(vertices)
        vertices.extend([rings[0, 0], *rings[1:-1].reshape(-1, 3), rings[-1, 0]])
        shades.extend([shade] * (len(vertices)-base))
        idx = np.arange(base+1, len(vertices)-1).reshape(-1, n)
        nxt = np.roll(idx, -1, axis=1)
        triangles.extend(zip([base]*n, nxt[0], idx[0]))
        triangles.extend(zip(idx[:-1].flat, nxt[:-1].flat, idx[1:].flat))
        triangles.extend(zip(nxt[:-1].flat, nxt[1:].flat, idx[1:].flat))
        triangles.extend(zip(idx[-1], nxt[-1], [len(vertices)-1]*n))

    def oval(centre, radii, shade):
        a = np.arange(24)*np.pi/12
        t = np.linspace(-np.pi/2, np.pi/2, 15)[:, None]
        xyz = np.stack(np.broadcast_arrays(np.cos(t)*np.cos(a), np.cos(t)*np.sin(a), np.sin(t)), -1)
        shell(centre + radii*xyz, shade)

    def limb(start, end, r, s, shade):
        # Two hemispheres with a tapered sleeve between them.
        z = unit(np.subtract(end, start))
        x = unit(np.cross(z, np.eye(3)[np.argmin(abs(z))]))
        y = np.cross(z, x)
        a = np.arange(16)[:, None]*np.pi/8
        ring = np.cos(a)*x + np.sin(a)*y
        t = np.linspace(0, np.pi/2, 5)[:, None, None]
        shell(np.concatenate((start + r*(np.sin(t)*ring - np.cos(t)*z),
                              end + s*(np.cos(t)*ring + np.sin(t)*z))), shade)

    # Offset knees and feet leave negative space between the legs in the shadow.
    for sign in (-1, 1):
        hip = (0., .095*sign, .882)
        knee = (-.075+.095*sign, .143*sign, .49)
        ankle = (.185*sign, .21*sign, .104)
        limb(hip, knee, .094, .066, .40)
        limb(knee, ankle, .069, .042, .34)
        limb(ankle, (ankle[0], ankle[1], .171), .057, .055, .23)
        oval((ankle[0]-.06, ankle[1], .062), (.143, .068, .062), .21)
    oval((0., 0., .916), (.128, .191, .143), .38)
    limb((0., 0., 1.), (-.023, 0., 1.27), .139, .154, .69)
    oval((-.024, 0., 1.274), (.145, .212, .167), .70)
    limb((-.024, 0., 1.37), (-.043, 0., 1.52), .076, .063, .84)
    oval((-.067, 0., 1.606), (.108, .093, .14), .86)
    oval((-.165, 0., 1.595), (.026, .019, .027), .84)
    oval((-.041, 0., 1.651), (.126, .105, .121), .22)
    oval((.048, 0., 1.733), (.056, .057, .056), .23)
    for sign in (-1, 1):
        oval((-.042, .09*sign, 1.601), (.021, .016, .031), .73)
        shoulder = (-.021, .185*sign, 1.327)
        elbow = (.09*sign, .414*sign, 1.211+.10*sign)
        wrist = ((-.272, -.568, 1.015) if sign < 0 else (-.049, .592, 1.455))
        limb(shoulder, elbow, .073, .052, .66)
        limb(elbow, wrist, .055, .034, .59)
        # Splayed digits are sub-texel at the nominal 512 face resolution.
        along = unit(np.subtract(wrist, elbow))
        across = unit(np.cross(along, [1., 0., 0.]))
        palm = wrist + .068*along
        limb(wrist, palm, .034, .042, .84)
        for offset, length in zip((-.034, -.011, .011, .034), (.063, .084, .092, .081)):
            limb(palm + offset*across, palm + length*along + 1.72*offset*across, .011, .009, .84)
        limb(wrist + .04*along, palm + .019*along + .08*across, .018, .011, .84)
    return np.array(vertices, 'f4'), np.array(triangles, 'u4'), np.array(shades)


def camera(v, indices, shade, eye, target, focal):
    """Rasterize opaque camera triangles at pixel centres with perspective-correct shading."""
    front = unit(target-eye)
    right = unit(np.cross(front, [0., 0., 1.]))
    up = np.cross(right, front)
    x, y = np.meshgrid(np.arange(W)+.5-W/2, np.arange(H)+.5-H/2)
    rays = front + (x[..., None]*right + y[..., None]*up)/focal
    require(rays[..., 2].max() < 0, 'floor horizon inside crop')
    floor = eye - rays * (eye[2]/rays[..., 2:])
    floor[..., 2] = 0.
    beauty = .35 + .61*unit(LAMP-floor)[..., 2]

    a, b, c = v[indices].transpose(1, 0, 2)
    normals = np.zeros_like(v)
    np.add.at(normals, indices, np.cross(b-a, c-a)[:, None])
    normals = unit(normals)
    diffuse = np.maximum(0, (normals*unit(LAMP-v)).sum(1))
    colour = shade * (.43 + .52*diffuse + .09*normals[:, 2])

    # Vectorize only the work inside each triangle's screen bounding box.
    depth = (v-eye) @ front
    xy = ((v-eye) @ np.stack((right, up)).T)*(focal/depth[:, None]) + [(W-1)/2, (H-1)/2]
    tri = xy[indices]
    lo = np.ceil(tri.min(1)).astype(int)
    hi = np.floor(tri.max(1)).astype(int)
    require((lo >= 0).all() and (hi < [W, H]).all() and depth.min()>0, 'figure cropped')
    width, height = (hi-lo+1).T
    count = width*height
    ids = np.repeat(np.arange(len(tri)), count)
    k = np.arange(len(ids)) - (count.cumsum()-count)[ids]
    u, w = (lo[ids] + np.stack((k%width[ids], k//width[ids]), 1)).T
    i, j, l = tri[ids].transpose(1, 0, 2)
    def cross(a, b):
        return a[:, 0]*b[:, 1] - a[:, 1]*b[:, 0]
    p = np.stack((u, w), 1)
    area = cross(j-i, l-i)
    weights = np.stack((cross(j-p, l-p), cross(l-p, i-p), cross(i-p, j-p)), 1)
    inside = (area!=0) & (weights*np.sign(area[:, None])>=0).all(1)
    corners = indices[ids[inside]]
    weights = weights[inside]/area[inside, None]/depth[corners]
    inv = weights.sum(1)
    pixel = w[inside]*W + u[inside]
    closest = np.zeros((H, W))
    np.maximum.at(closest.ravel(), pixel, inv)
    keep = inv == closest.ravel()[pixel]
    beauty.ravel()[pixel[keep]] = ((weights*colour[corners]).sum(1)/inv)[keep]
    mask = closest==0
    return mask, beauty.astype('f4'), floor[mask]


def light(mesh, mask, floor):
    h = float(LAMP[2])
    axes = np.array(pq.FACES)
    faces = np.zeros((6, 4, 4), 'f4')
    faces[:, 0, :3] = LAMP
    faces[:, 0, 3], faces[:, 3, 3] = pq.NEAR, FAR
    faces[:, 1:3, :3] = axes[:, 1:] * np.array([-1., 1.])[:, None]*(sf.CORE/sf.SIDE)
    faces[:, 3, :3] = axes[:, 0]
    points, gradients = sf.project(floor-LAMP, h, FAR)
    # z0 is at texel centre (0,0), including the guard. Use unbiased XY
    # and move the horizontal comparison plane 1 mm towards the lamp.
    k = pq.NEAR/(FAR-pq.NEAR)
    slopes = -k*FAR/(h-.001)*axes[:, 1:, 2]*[-1, 1]*(2/sf.CORE)
    z0 = -k*(1+FAR/(h-.001)*axes[:, 0, 2]) - slopes.sum(1)*((sf.SIDE-1)/2)
    slopes, z0 = slopes.astype('f4'), z0.astype('f4')
    face = points[:, 3].astype(int)
    require(np.array_equal(gradients, slopes[face]) and
            np.allclose(points[:, 2], z0[face]+(points[:, :2]*gradients).sum(1), atol=3e-9, rtol=0),
            'receiver plane mismatch')
    blocked = np.zeros_like(mask)
    blocked[mask] = point_rays.blocked(mesh, [LAMP], floor)[0]
    disk = np.zeros(mask.shape, 'f4')
    disk[mask] = point_area.visibility(mesh, [LAMP], floor, RADIUS, SAMPLES)[0]
    return SimpleNamespace(faces=faces, height=h, points=points, slopes=slopes, z0=z0,
                           valid=mask, blocked=blocked, edge=pq.boundary(mask, blocked), disk=disk)


def scenes():
    """Yield the same caster and emitter viewed from two different angles."""
    require(sf.CORE==512 and sf.SIDE==544, 'expected 16 texel guard')
    v, indices, shade = figure()
    mesh = v[indices]
    for tick, (eye, target, focal) in enumerate((
            ((3.3, -5., 3.65), (1.04, 0., .72), 808.),
            ((-.78, 4.4, 4.84), (.87, 0., .45), 945.)), 1):
        mask, beauty, floor = camera(v, indices, shade, np.array(eye), target, focal)
        yield SimpleNamespace(tick=tick, v=v, indices=indices, mask=mask,
                              beauty=beauty, lights=[light(mesh, mask, floor)])
