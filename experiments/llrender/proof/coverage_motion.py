# SPDX-License-Identifier: GPL-3.0-or-later
"""Six full-detail avatar poses and point-lamp centre rays on the split-shadow test floor."""
import argparse
from collections import defaultdict
import json
from pathlib import Path
from types import SimpleNamespace

import triangle_repetition as rpt
import coverage_room as room
import numpy as np
import point_rays
from replay import require

tr = rpt.tr
SIDE, CORE = room.SIDE, room.CORE
GRID = 256


def ground(mesh):
    # Match split_receivers._surfaces using the bounds of referenced vertices.
    active = mesh.reshape(-1,3)
    lo, hi = active.min(0).astype(float), active.max(0).astype(float)
    x, y = (lo[:2]+hi[:2])*.5
    axis = (np.arange(GRID)+.5)*(4/GRID)-2
    xy = np.stack(np.meshgrid(x+axis, y+axis), axis=-1)
    return np.column_stack((xy.reshape(-1,2), np.full(GRID*GRID, lo[2]-.001)))


def light(floor, packed, rows, commands, key):
    lamp = packed[rows[0],0,:3].astype(float)
    height = lamp[2]-floor[0,2]
    if height <= 0:
        return None
    delta = floor-lamp
    far = float(packed[rows[0],3,3])
    # Preserve the recorded guarded projections, including their float32
    # rounding. Admit only interior receivers and only on admitted faces.
    owners = np.full(len(floor),-1,dtype='i1')
    xy = np.empty((len(floor),2),'f4')
    layers = np.full(len(packed),-1,dtype='i1')
    front = np.array(room.pq.FACES)[:,0]
    for row in rows:
        face = packed[row].astype(float)
        i, = np.flatnonzero((front == face[3,:3]).all(axis=1))
        require(i not in layers and far == face[3,3], 'ambiguous point projection')
        layers[row] = i
        u, v, t = face[1:,:3] @ delta.T
        limit = t*(CORE/SIDE)
        mask = (t > face[0,3]) & (t < far) & (abs(u)<limit) & (abs(v)<limit)
        require((owners[mask]<0).all(), 'overlapping face interiors')
        owners[mask] = i
        xy[mask,0] = (u[mask]/t[mask]+1)*(SIDE/2)-.5
        xy[mask,1] = (v[mask]/t[mask]+1)*(SIDE/2)-.5
    valid = owners>=0
    if not valid.any():
        return None
    # The receiver plane and centre rays both stop 1 mm vertically above
    # ground. The split-shadow self-receiver axial bias does not apply here.
    faces, h, points, slopes, z0 = room.projection(
        np.array([lamp[0],lamp[1],height]),far,delta[valid])
    faces[:,0,2] = lamp[2]
    require(np.array_equal(faces[layers[rows]],packed[rows]) and
            np.array_equal(points[:,3],owners[valid]) and
            np.allclose(points[:,:2],xy[valid],rtol=0,atol=np.spacing(np.float32(SIDE))),
            'guarded cube drift')
    points[:,:2] = xy[valid]
    jobs = commands[layers[commands[:,4]]>=0]
    jobs[:,4] = layers[jobs[:,4]]
    if not len(jobs):
        # A padded avatar box can admit a face whose actual triangles all
        # miss it. Preserve the clear layer and avoid a zero-byte MDI upload.
        jobs = np.array([[0,1,0,0,layers[rows[0]]]],'u4')
    require(jobs[:,4].max()<6, 'invalid shadow draw')
    # Like split-shadow, clip at axial far = 1.5 * lamp radius. Also count
    # receivers outside a Euclidean sphere of that radius for interpretation.
    in_range = np.einsum('ij,ij->i',delta,delta)<far*far
    outside = int(np.count_nonzero(valid & ~in_range))
    return SimpleNamespace(key=key, faces=faces, height=h, points=points, slopes=slopes,
                           z0=z0, valid=valid.reshape(GRID,GRID), jobs=jobs, outside_radius=outside,
                           in_range=in_range.reshape(GRID,GRID))


def recover(folder, tick, key, bounds, record, reference, *, on_part=None):
    source = rpt.vr.sample(folder/'packets'/f'{tick}.m1')
    centre, packed, count = rpt.point_faces(source,bounds)
    xyz, tri, nz, coverage, digest = tr.st.geometry(folder,tick,key,bounds,on_part=on_part)
    require(digest==record['geometry_sha256'] and coverage['complete_linked_geometry'] and
            not coverage['parts_outside_padded_body_bounds'] and count==record['lamps'] and
            len(packed)==record['faces'], 'changed geometry or light census')
    v = np.ascontiguousarray(xyz-centre,'f4')
    indices = np.ascontiguousarray(tri[nz],'u4')
    mesh = v[indices]
    floor = ground(mesh)
    jobs, keep = tr.prepare(v,indices,packed)
    tr.audit(v,indices,packed,jobs,keep)
    require(reference['geometry']['full']==dict(triangles=len(indices),commands=len(jobs),
            submitted=int(jobs[:,0].sum())//3), 'different full-detail caster stream')
    accepted = rpt.vr.point_sets(source.lamps,source.eye,set(),set())[1]
    keys = {tuple(np.asarray(np.asarray(l.position)-centre,'f4')):l.key
            for l in source.lamps if l.key in accepted}
    groups = defaultdict(list)
    for i, face in enumerate(packed):
        groups[tuple(face[0,:3])].append(i)
    require(len(groups)==count, 'coincident lamp origins')
    lights = []
    for origin, rows in groups.items():
        item = light(floor,packed,rows,jobs,keys[origin])
        if item is not None:
            lights.append(item)
    require(lights and sum(len(l.points) for l in lights)==reference['samples_by_view'][6],
            'ground sample census changed')
    # A single BVH serves all lamps and all pixels of this pose.
    truth = point_rays.blocked(mesh,[l.faces[0,0,:3] for l in lights],floor)
    for item, blocked in zip(lights,truth,strict=True):
        item.blocked = blocked.reshape(GRID,GRID)
        item.edge = room.pq.boundary(item.valid,item.blocked)
    return SimpleNamespace(tick=tick, key=key, centre=centre, height=float(floor[0,2]),
                           floorXY=np.ascontiguousarray(floor[:,:2].reshape(GRID,GRID,2)),
                           v=v, indices=indices, mask=np.ones((GRID,GRID),bool), lights=lights)


def scenes(folder, *, on_part=None):
    """CPU only. Geometry and floorXY are relative to centre. Each light owns its MDI jobs."""
    folder = Path(folder)
    records = json.loads(rpt.TARGET.read_bytes())['poses']
    reference = json.loads(rpt.TARGET.with_name('split-shadow.json').read_bytes())['poses']
    require(len(records)==6 and (SIDE,CORE)==(544,512), 'unexpected motion corpus')
    for (tick,key,bounds,_), record, ref in zip(tr.st.assignments(folder),records,reference,strict=True):
        require(tick==record['tick']==ref['tick'], 'different pose order')
        yield recover(folder,tick,key,bounds,record,ref,on_part=on_part)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    for scene in scenes(parser.parse_args().folder):
        print(scene.tick,len(scene.indices),len(scene.lights),
              sum(len(l.points) for l in scene.lights),
              sum(l.outside_radius for l in scene.lights),
              sum(l.blocked[l.valid].sum() for l in scene.lights),
              sum(l.edge.sum() for l in scene.lights),flush=True)
