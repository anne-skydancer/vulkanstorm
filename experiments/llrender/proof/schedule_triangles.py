# SPDX-License-Identifier: GPL-3.0-or-later
"""Reproject recovered M1GM geometry for the M1SP schedule_demand cohort."""
import argparse
from collections import Counter
from dataclasses import dataclass
import hashlib
import json
import math
import os
from pathlib import Path
import struct

os.environ['OPENBLAS_NUM_THREADS'] = '1'
os.environ['MKL_NUM_THREADS'] = '1'
os.environ['OMP_NUM_THREADS'] = '1'
import numpy as np

import schedule_demand as sd
from replay import HUD, RIGGED, UNKNOWN, decode, require, sha
from room import ISSUES, skin, unpack

SIZES = (256,512,1024)
TARGET = sd.EVIDENCE/'schedule-triangles.json'


@dataclass(frozen=True)
class Projection:
    origin: np.ndarray
    axes: np.ndarray
    near: float
    far: float
    family: str


def projections(lamp, bounds):
    """Same ideal interiors as schedule_demand. Each camera looks along positive depth."""
    _,spot,pose,light = lamp
    origin = np.array(pose[:3],dtype=float)
    right,up,front = np.array(sd.axes(pose[3:7] if spot else (0,0,0,1)))
    reach = light[6]*1.5
    dist = 0.
    if spot:
        sx,sy,sz = pose[7:]
        ty = math.tan(.5*light[3])
        tx = ty*sx/sy
        dist = .5*sy/ty
        origin += front*(.5*sz-dist)
        if max(tx,ty)<=1.05:
            yield Projection(origin,np.array((right/tx,up/ty,front)),dist+.01,dist+reach,'spot')
            return
    # LLProjectorShadows::cube_face_basis in world space. No guard overdraw.
    back = -front
    faces = [(right,up,front)]
    if not spot or tx>1:
        faces.extend(((back,up,right),(front,up,-right)))
    if not spot or ty>1:
        faces.extend(((right,back,up),(right,front,-up)))
    if not spot:
        faces.append((-right,up,back))
    center = (np.array(bounds[:3])+bounds[3:])*.5-origin
    half = (np.array(bounds[3:])-bounds[:3])*.5+sd.PAD
    near,far = max(.05,dist+.01),dist+reach
    for r,u,f in faces:
        if sd.overlaps(center,half,f,r,u,1,1,near,far):
            yield Projection(origin,np.array((r,u,f)),near,far,'wide_spot' if spot else 'point')


def assignments(folder):
    witness = json.loads((sd.EVIDENCE/'schedule-demand.json').read_bytes())
    angles = (folder/'packets'/'angles.bin').read_bytes()
    require(sha(angles)==witness['angles_sha256'] and
            sha((folder/'session.json').read_bytes())==witness['session_sha256'],'wrong session')
    stream = hashlib.sha256()
    samples = {}
    for sample in witness['samples']:
        tick = sample['tick']
        eye = struct.unpack_from('<3f',angles,12+(sample['display']-1)*944+56)
        avatars,lamps,digest = sd.census(folder,tick,eye)
        stream.update(bytes.fromhex(digest))
        samples[tick] = avatars,lamps,sample
    require(stream.hexdigest()==witness['census_digest_chain_sha256'],'wrong census series')
    common = set.intersection(*(set(a) for a,_,_ in samples.values()))
    keys = [k for k in common if np.ptp([a[k][0] for a,_,_ in samples.values()])<.002]
    require(len(keys)==1,'ambiguous camera-follow proxy')
    previous = set()
    for tick,(avatars,lamps,sample) in samples.items():
        bounds = avatars[keys[0]][1]
        groups = []
        for lamp in lamps:
            d = sd.demand(lamp,bounds,sd.PAD)
            if d and d.faces:
                groups.append(sd.Demand(d.key,d.faces,d.energy,bool(sd.demand(lamp,bounds,0))))
        previous,summary = sd.admit(groups,previous)
        require(summary==sample['padded'],'changed admission')
        # Replay residency from tick 9, then measure the six loaded censuses.
        if tick<12:
            continue
        views = []
        for lamp in lamps:
            if lamp[0] in previous:
                faces = list(projections(lamp,bounds))
                require(len(faces)==sd.demand(lamp,bounds,sd.PAD).faces,'wrong cube coverage')
                views.extend(faces)
        require(len(views)==summary['admitted_faces'],'wrong admission size')
        yield tick,keys[0],bounds,views


def geometry(folder,tick,key,bounds,*,on_part=None):
    path = folder/'packets'/f'{tick}.m1'
    raw,payload = path.read_bytes(),path.with_suffix('.m1g').read_bytes()
    source = decode(raw)
    frame = unpack(raw,payload)
    # unpack validates pairing, CRCs, skin palettes and post-skin enclosure.
    # Keep original census flags before unpack replaces bounds with exact skins.
    linked = {k:o for k,o in source.items.items() if o.key==key or o.parent==key}
    owners = {k:o for k,o in linked.items() if not o.flags&HUD}
    stats = Counter()
    issue_counts = Counter()
    xyz,indices,nonzero = [],[],[]
    lo,hi = np.array(bounds[:3])-sd.PAD,np.array(bounds[3:])+sd.PAD
    offset = 0
    for slot,o in owners.items():
        stats['unknown_source_bounds'] += int(bool(o.flags&UNKNOWN))
        mesh = frame.meshes.get(slot)
        if not mesh or not mesh.parts:
            stats['absent_or_empty'] += 1
        if not mesh:
            continue
        for i,name in enumerate(ISSUES):
            if mesh.issues&(1<<i):
                issue_counts[name] += 1
        kind = 'body' if o.key==key else 'rigged' if o.flags&RIGGED else 'rigid'
        stats[kind+'_objects'] += 1
        if kind!='body':
            # captureVolume in render_extract/mesh_source.h marks every omitted face
            # with an issue except LLVolume's explicit one-vertex NoGeometry sentinel.
            skipped = len(set(range(o.faces))-{p.face for p in mesh.parts})
            stats['unresolved_faces' if mesh.issues else 'no_geometry_faces'] += skipped
        for part in mesh.parts:
            v = skin(part)
            require(np.isfinite(v).all(),'invalid skinned vertex')
            if on_part is not None:
                on_part(part,offset,kind)
            xyz.append(v)
            indices.append(part.indices.reshape(-1,3)+offset)
            offset += len(v)
            n = len(part.indices)//3
            nonzero.append(np.full(n,part.material.base[3]!=0,dtype=bool))
            stats['parts'] += 1
            stats[kind+'_triangles'] += n
            if part.material.base[3]==0:
                stats['zero_base_alpha_triangles'] += n
            if np.any(v<lo) or np.any(v>hi):
                stats['parts_outside_padded_body_bounds'] += 1
    require(xyz and stats['body_objects']==1,'missing camera-follow body')
    total = sum(len(a) for a in indices)
    coverage = dict(non_hud_objects=len(owners),excluded_huds=len(linked)-len(owners),
                    unknown_source_bounds=stats['unknown_source_bounds'],
                    absent_or_empty=stats['absent_or_empty'],mesh_issues=dict(issue_counts),
                    no_geometry_faces=stats['no_geometry_faces'],unresolved_faces=stats['unresolved_faces'],
                    complete_linked_geometry=not (issue_counts or stats['absent_or_empty']),
                    parts_outside_padded_body_bounds=stats['parts_outside_padded_body_bounds'],
                    parts=stats['parts'],vertices=offset,triangles=total,
                    body=stats['body_triangles'],rigged=stats['rigged_triangles'],
                    rigid=stats['rigid_triangles'],zero_base_alpha=stats['zero_base_alpha_triangles'])
    return np.concatenate(xyz),np.concatenate(indices),np.concatenate(nonzero),coverage,sha(payload)


def dimensions(area,extent):
    keep = area>1.e-18
    valid = int(np.count_nonzero(keep))
    count = Counter(degenerate=len(area)-valid,valid=valid)
    if valid<len(area):
        area,extent = area[keep],extent[keep]
    count['area'] = float(area.sum())
    for size in SIZES:
        small = area < 1./(size*size)
        count['small',size] = int(np.count_nonzero(small))
        count['small_area',size] = float(area.sum(where=small))
        count['compact',size] = int(np.count_nonzero(extent <= 2./size))
    return count


def measure_face(vertices,triangles,view,mask=None,subset=None):
    """Classify before division. Clip-plane crossings are excluded, never clamped."""
    x,y,z = view.axes @ (vertices-view.origin).T
    codes = ((z<view.near).astype('u1') | ((z>view.far).astype('u1')<<1) |
             ((x < -z).astype('u1')<<2) | ((x>z).astype('u1')<<3) |
             ((y < -z).astype('u1')<<4) | ((y>z).astype('u1')<<5))
    a,b,c = codes[triangles.T]
    outside = int(np.count_nonzero(a & b & c))
    inside = (a | b | c)==0
    n = int(np.count_nonzero(inside))
    stats = Counter(tested=len(triangles),outside=outside,clip_or_straddle=len(triangles)-n-outside)
    if mask is not None:
        tested = int(np.count_nonzero(mask))
        rejected = int(np.count_nonzero(((a & b & c)!=0)&mask))
        filtered = mask[inside]
        subset.update(tested=tested,outside=rejected,
                      clip_or_straddle=tested-rejected-int(np.count_nonzero(filtered)))
    if not n:
        return stats
    # Distances in fractions of the face interior. UV origin cancels in area and extents.
    safe = np.where(codes==0,.5/z.clip(min=view.near),0.)
    x *= safe
    y *= safe
    ids = triangles.T if n==len(triangles) else triangles[inside].T
    x0,x1,x2 = x[ids]
    y0,y1,y2 = y[ids]
    area = np.abs((x1-x0)*(y2-y0)-(x2-x0)*(y1-y0))*.5
    extent = np.maximum(np.maximum(np.maximum(x0,x1),x2)-np.minimum(np.minimum(x0,x1),x2),
                        np.maximum(np.maximum(y0,y1),y2)-np.minimum(np.minimum(y0,y1),y2))
    stats.update(dimensions(area,extent))
    if mask is not None:
        subset.update(dimensions(area[filtered],extent[filtered]))
    return stats


def summary(counts):
    fields = ('tested','outside','clip_or_straddle','degenerate','valid')
    require(counts['tested']==sum(counts[k] for k in fields[1:]),'projection accounting')
    def metric(size,name):
        n = counts[name,size]
        result = dict(count=n,percent=round(100*n/counts['valid'],4) if counts['valid'] else None)
        if name=='small':
            result['area_percent'] = (round(100*counts['small_area',size]/counts['area'],4)
                                      if counts['area'] else None)
        return result
    return {**{k:counts[k] for k in fields},'resolutions':{
        str(s):dict(area_lt_one=metric(s,'small'),box_le_2x2=metric(s,'compact')) for s in SIZES}}


def measure(folder):
    total = Counter()
    nonzero_counts = Counter()
    families = {k:Counter() for k in ('point','wide_spot','spot')}
    rows = []
    for tick,key,bounds,views in assignments(folder):
        vertices,indices,nonzero,coverage,digest = geometry(folder,tick,key,bounds)
        current = Counter()
        subset = Counter()
        for view in views:
            counts = measure_face(vertices,indices,view,nonzero,subset)
            current.update(counts)
            families[view.family].update(counts)
        total.update(current)
        nonzero_counts.update(subset)
        require(current['tested']==len(views)*coverage['triangles'],'missing projections')
        require(subset['tested']==len(views)*(coverage['triangles']-coverage['zero_base_alpha']),
                'zero alpha subset mismatch')
        rows.append(dict(tick=tick,geometry_sha256=digest,coverage=coverage,
                         faces=dict(Counter(v.family for v in views)),projected=summary(current)))
        print('tick',tick,'triangles',len(indices),'faces',len(views),'valid',current['valid'],flush=True)
        del vertices,indices,nonzero
    return dict(spdx='GPL-3.0-or-later',
                demand_sha256=sha((sd.EVIDENCE/'schedule-demand.json').read_bytes()),
                complete_linked_geometry=all(row['coverage']['complete_linked_geometry'] for row in rows),
                method=[
                    'Use padded schedule-demand admission and the same camera-follow proxy, with residency from sample 9.',
                    'Re-skin every recovered non-HUD linked part in float64. Project indexed triangles once per assigned '
                    'shadow face with authored perspective or an ideal 90 degree cube interior, without guard bands.',
                    'Outside means all vertices fail a common plane. Omit other straddling triangles without clipping. '
                    'Exclude inside triangles with projected area <= 1e-18 of a face, including edge-on cases.',
                    'Percentages weight valid triangle-face instances equally. Resolutions are hypothetical square interiors. '
                    'The box metric tests both continuous dimensions <= 2 texels, not hardware quad occupancy.',
                    'area_percent sums the continuous area of subtexel triangles as a share of all valid projected area. '
                    'Overlapping layers contribute individually. This does not measure atlas occupancy.'
                ],
                limits=[
                    'Completeness refers only to the recovered body and linked attachment records in these censuses. '
                    'No self identifier, unlinked object attribution or exact live draw census is available.',
                    'A nonzero-base-alpha sensitivity check omits parts whose recorded base alpha equals zero. '
                    'Actual opacity depends on textures and material mode. Body records use a placeholder material.',
                    'Includes both windings, transparent parts and occluded triangles. Material discard, backface culling, '
                    'guard expansion, actual resident pages, filtering and GPU cost are not measured.'
                ],aggregate=summary(total),nonzero_base_alpha=summary(nonzero_counts),
                families={k:summary(v) for k,v in families.items()},samples=rows)


def checks():
    view = Projection(np.zeros(3),np.eye(3),.1,10,'point')
    vertices = np.array([[0,0,1],[.01,0,1],[0,.01,1],[0,0,-1],[-1,0,2]],float)
    triangles = np.array([[0,1,2],[0,1,3],[3,3,3],[0,0,1],[0,4,2]])
    subset = Counter()
    counts = measure_face(vertices,triangles,view,np.array([True,False,True,True,False]),subset)
    require([subset[k] for k in ('valid','degenerate','outside','clip_or_straddle')]==[1,1,1,0],
            'subset classification')
    require(json.loads(json.dumps(summary(counts)))==summary(counts),'portable summary')
    require([counts[k] for k in ('valid','degenerate','outside','clip_or_straddle')]==[2,1,1,1],
            'classification')
    require([counts['small',s] for s in SIZES]==[1,0,0] and
            [counts['compact',s] for s in SIZES]==[1,0,0],'triangle dimensions')
    require(math.isclose(counts['area'],.0006375) and
            math.isclose(counts['small_area',256],.0000125),'perspective area')
    pose = (0,0,0,0,0,0,1,1,1,1)
    lamp = (1,1,1,math.pi/2,0,0,2,1,0)
    cube = list(projections((0,False,pose,lamp),(-1,-1,-1,1,1,1)))
    require(len(cube)==6 and sum(measure_face(vertices,triangles[:1],v)['valid'] for v in cube)==1,
            'point cube')
    narrow, = projections((0,True,pose,lamp),(-1,-1,-1,1,1,1))
    projected = measure_face(vertices*(1,1,-1),triangles[:1],narrow)
    require(narrow.family=='spot' and math.isclose(projected['area'],.0000125),'narrow projector')


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path,nargs='?')
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    checks()
    if args.folder:
        result = measure(args.folder)
        if args.record:
            TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
        require(result==json.loads(TARGET.read_bytes()),'triangle evidence mismatch')
        print(result['aggregate'])
    elif args.record:
        parser.error('specify the source session')
    else:
        print('Triangle checks passed')
