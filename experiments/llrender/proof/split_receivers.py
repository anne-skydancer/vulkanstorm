# SPDX-License-Identifier: GPL-3.0-or-later
"""Full-detail avatar and synthetic ground receivers for guarded point faces."""
import numpy as np

from replay import require
from virtual_replay import CELL, CORE


def _surfaces(body, extra, active):
    # Unproject every covered pixel centre of the six fixed reference views.
    # The first camera looks at the back. The body covers the full physical
    # viewport, whereas lamp projection already includes its guard scaling.
    require(body.shape == (6, CELL, CELL) and extra.shape == (6, 4, 4),
            'expected six complete body views')
    for view, (cam, layer) in enumerate(zip(extra.astype(float), body, strict=True)):
        y, x = np.nonzero(layer)
        require(len(y) and min(y.min(), x.min()) > 0 and max(y.max(), x.max()) < CELL-1,
                'empty or clipped body view')
        n, f = cam[0, 3], cam[3, 3]
        t = n*f / (n + layer[y, x].astype(float)*(f-n))
        rays = np.column_stack(((2*x+1)/CELL-1, (2*y+1)/CELL-1, np.ones(len(x))))
        yield view, cam[0, :3] + t[:, None]*(rays @ np.linalg.inv(cam[1:, :3]).T)

    # A 4 m square one millimetre below the active geometry. Centre it on the
    # bounds so index repetition and local mesh density cannot shift the grid.
    lo, hi = active.min(axis=0).astype(float), active.max(axis=0).astype(float)
    centre = (lo+hi)*.5
    offsets = (np.arange(256)+.5)*(4/256)-2
    x, y = np.meshgrid(centre[0]+offsets, centre[1]+offsets)
    yield 6, np.column_stack((x.ravel(), y.ravel(), np.full(x.size, lo[2]-.001)))


def receivers(body, extra, faces, active, normals):
    """Yield pixel x, y, biased reversed depth and its change per x/y texel."""
    faces = faces.astype(float)
    for view, world in _surfaces(body, extra, active):
        normal = normals[view] if view<6 else np.broadcast_to([0.,0.,1.],world.shape)
        require(normal.shape==world.shape,'normal coverage')
        for i, face in enumerate(faces):
            if view == 6 and face[0, 2] <= world[0, 2]:
                continue
            u, v, t = face[1:, :3] @ (world-face[0, :3]).T
            n, f = face[0, 3], face[3, 3]
            # Only the interior owns receivers. The guard remains available
            # for taps straddling a cube edge.
            limit = t*(CORE/CELL)
            mask = (t > n) & (t < f) & (abs(u) < limit) & (abs(v) < limit)
            if not mask.any():
                continue
            d = t[mask]
            end = np.maximum(n, d*(1-1/CORE)-.001)
            pixels = np.empty((len(d), 3), dtype='f4')
            pixels[:, 0] = (u[mask]/d+1)*(CELL/2)-.5
            pixels[:, 1] = (v[mask]/d+1)*(CELL/2)-.5
            pixels[:, 2] = n*(f-end)/((f-n)*end)
            # Intersect the actual geometric plane, translated parallel
            # to itself so the centre uses the original axial bias. For
            # p-o = t*ray and c = N.(p-o), 1/t = N.ray/c. Face axes
            # already carry CORE/CELL to include the guard.
            N = normal[mask]
            c = np.einsum('ij,ij->i',N,world[mask]-face[0,:3])*end/d
            right_up = face[1:3,:3]*(CELL/CORE)
            slope = np.zeros((len(d),2),'f4')
            finite = abs(c)>1e-12
            slope[finite] = ((2*n*f/((f-n)*CORE))*(N[finite]@right_up.T)/c[finite,None])
            require(np.isfinite(slope).all(),'invalid gradient')
            yield view, i, pixels, slope, int((~finite).sum())
