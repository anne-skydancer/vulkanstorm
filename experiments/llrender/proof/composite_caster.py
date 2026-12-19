# SPDX-License-Identifier: GPL-3.0-or-later
"""Compact joint-driven body plus mesh-derived, independently skinned shadow parts."""
import argparse
from collections import Counter
from dataclasses import dataclass
import hashlib
from pathlib import Path
import struct
from types import SimpleNamespace

import schedule_triangles as st
import coverage_person as body
import numpy as np
from proxy_reduce import simplify
from replay import require
from room import skin

# Three 16-byte lanes per input to the Slang position producer.
INPUT = np.dtype([('pos','<f4',4),('joints','<u4',4),('weights','<f4',4)])
BUDGET = 6100


def identity(p):
    # Topology cache shared across wearers. A material change affects
    # routing and receiver publication even where geometry is reusable.
    h = hashlib.sha256(struct.pack('<III',len(p.vertices),len(p.indices),len(p.palette)))
    h.update(p.vertices)
    h.update(p.indices)
    return h.digest()


def route(m):
    if m.base[3]==0:
        return 'invisible'
    # M1SP mode 3 also represents an unknown legacy alpha policy.
    if m.alpha not in (0,1,2):
        return 'unresolved'
    if m.alpha in (1,2) and m.texture and m.pixels is None:
        return 'unresolved'
    if m.alpha==1 or (not m.pbr and m.base[3]<1):
        return 'transmission'
    return 'cutout' if m.alpha==2 else 'solid'


def separate(parts):
    """Keep cutouts, transmitting surfaces and uncertain materials intact.

    The proxy and the detailed list together own the shadow geometry. A
    material transition changes the list even when the bind stream is reused.
    No alpha-sensitive part can participate in opaque duplicate removal.
    """
    solid,detailed = [],[]
    for p,offset,kind in parts:
        if kind=='body':
            continue
        policy = route(p.material)
        if policy=='solid':
            solid.append((p,offset,kind))
        elif policy!='invisible':
            detailed.append((p,offset,kind))
    return solid,detailed


@dataclass
class Piece:
    subset: np.ndarray
    indices: np.ndarray


@dataclass(frozen=True)
class Range:
    first_vertex: int
    vertex_count: int
    first_triangle: int
    triangle_count: int
    # Every current material remains independently addressable, including
    # the distinct mask and blend on coincident geometry.
    owners: tuple


def allocate(weights,limits,budget):
    # Two triangles per part where possible so even a small isolated sheet
    # has a chance to keep both halves. Apportion the rest by surface area.
    counts = np.minimum(limits,2)
    require(counts.sum()<=budget,'budget cannot represent active parts')
    remaining = min(int(limits.sum()),budget)-int(counts.sum())
    while remaining:
        score = np.where(counts<limits,weights,0.)
        require(score.sum()>0,'bad allocation')
        share = score*remaining/score.sum()
        extra = np.minimum(limits-counts,np.floor(share).astype(int))
        if not extra.any():
            extra[np.argsort(-share,kind='stable')[:remaining]] = 1
        counts += extra
        remaining -= int(extra.sum())
    return counts


class Recipes:
    """One synchronous stand-in for an asset worker. No camera, lamp or stale pose inputs."""
    def __init__(self,budget=BUDGET):
        self.budget = budget
        self.sizes = {}
        self.parts = {}

    def prepare(self,parts,stats):
        active = []
        seen = {}
        weights,limits = [],[]
        for p,offset,kind in parts:
            if kind=='body':
                continue
            policy = route(p.material)
            stats[policy+'_triangles'] += len(p.indices)//3
            if policy=='invisible':
                continue
            digest = identity(p)
            # Combining coincident opaque coverage is legal only for the
            # opaque silhouette comparison. Keep all original material owners.
            token = (digest,p.palette.tobytes())
            if token in seen:
                seen[token].append((p.key,p.face,p.material))
                stats['duplicate_parts'] += 1
                continue
            seen[token] = [(p.key,p.face,p.material)]
            if digest not in self.sizes:
                # The first exposure estimates world-space importance once.
                # Never simplify posed triangles or retain those positions.
                a,b,c = skin(p)[p.indices.reshape(-1,3)].transpose(1,0,2)
                area = np.linalg.norm(np.cross(b-a,c-a),axis=1).sum()*.5
                self.sizes[digest] = max(float(area),1.e-9)**.8
            weights.append(self.sizes[digest])
            limits.append(len(p.indices)//3)
            active.append((digest,p,offset,kind,seen[token]))
        if not active:
            return []
        quotas = allocate(np.array(weights),np.array(limits),self.budget)
        result = []
        for (digest,p,offset,kind,owners),quota in zip(active,quotas,strict=True):
            tag = (digest,int(quota))
            if tag not in self.parts:
                indices = p.indices.reshape(-1,3)
                reduced,_ = simplify(p.vertices['position'],indices,[len(indices)],quota,'sloppy')
                require(len(reduced) and reduced.max()<len(p.vertices),'attachment boundary')
                subset,remap = np.unique(reduced.ravel(),return_inverse=True)
                self.parts[tag] = Piece(subset,remap.reshape(-1,3).astype('u4'))
                stats['built'] += 1
            else:
                stats['reused'] += 1
            piece = self.parts[tag]
            stats[kind+'_faces'] += len(piece.indices)
            result.append((p,offset,piece,tuple(owners)))
        return result

    def assemble(self,folder,scene,parts):
        v,tri,feet = body.person(folder,scene.tick,scene.key,scene.centre)
        stats = Counter()
        pieces = self.prepare(parts,stats)
        # Bind-pose data for retained vertices only. The articulated body
        # arrives already in the local frame and uses the identity palette.
        verts = np.zeros(len(v)+sum(len(t.subset) for _,_,t,_ in pieces),INPUT)
        uv = np.zeros((len(verts),2),'f4')
        ranges,first = [],len(tri)
        verts['pos'][:,3] = 1
        verts['pos'][:len(v),:3] = v
        verts['weights'][:len(v),0] = 1
        expected = np.empty((len(verts),3),'f4')
        expected[:len(v)] = v
        faces = [tri]
        bases = [np.eye(4,dtype='f4')[None,:3]]
        start,base = len(v),1
        for p,offset,t,owners in pieces:
            orig = p.vertices[t.subset]
            end = start+len(orig)
            uv[start:end] = orig['uv']
            ranges.append(Range(start,len(orig),first,len(t.indices),owners))
            first += len(t.indices)
            dst = verts[start:end]
            dst['pos'][:,:3] = orig['position']
            dst['weights'] = orig['weights']
            dst['weights'] /= dst['weights'].sum(1,keepdims=True)
            joints = np.where(dst['weights']>0,orig['joints'],0)
            used,remap = np.unique(joints.ravel(),return_inverse=True)
            dst['joints'] = remap.reshape(-1,4)+base
            palette = p.palette[used,:3].astype(float)
            palette[:,:,3] -= scene.centre
            bases.append(palette.astype('f4'))
            base += len(used)
            faces.append(t.indices+np.uint32(start))
            expected[start:end] = scene.v[offset+t.subset]
            start = end
        matrices = np.vstack(bases)
        # Identical matrices within a pose can share a compact palette.
        packed,inv = np.unique(matrices.reshape(-1,12),axis=0,return_inverse=True)
        verts['joints'] = inv.ravel()[verts['joints']]
        matrices = np.ascontiguousarray(packed.reshape(-1,3,4))
        faces = np.vstack(faces)
        require(faces.dtype==np.uint32 and faces.max()<len(verts) and
                np.isfinite(expected).all() and len(faces)<=len(tri)+self.budget,'bad compact mesh')
        stats.update(vertices=len(verts),triangles=len(faces),palette=len(matrices),
                     bytes_input=verts.nbytes+matrices.nbytes+faces.nbytes,
                     uv_bytes=uv.nbytes,material_owners=sum(len(r.owners) for r in ranges))
        return SimpleNamespace(v=expected,tri=faces,inputs=verts,bones=matrices,feet=feet,
                               body_count=len(v),body_faces=len(tri),stats=stats,uv=uv,ranges=ranges)


def save(folder,scene,model):
    folder.mkdir(exist_ok=True,parents=True)
    np.savez_compressed(folder/f'comp-{scene.tick}.npz',v=model.v,tri=model.tri,
        body_count=model.body_count,body_faces=model.body_faces,ground=scene.height)


def collect(folder,private):
    recipes = Recipes()
    for tick,key,bounds,_ in st.assignments(folder):
        parts = []
        xyz,indices,nz,info,_ = st.geometry(folder,tick,key,bounds,
            on_part=lambda p,i,k: parts.append((p,i,k)))
        require(info['complete_linked_geometry'],'incomplete pose')
        centre = (np.array(bounds[:3])+bounds[3:])*.5
        v = (xyz-centre).astype('f4')
        data = SimpleNamespace(tick=tick,key=key,centre=centre,v=v,
                               height=float(v[indices[nz].ravel(),2].min())-.001)
        model = recipes.assemble(folder,data,parts)
        print(tick,model.stats,flush=True)
        if private:
            save(private,data,model)


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--private',type=Path)
    args = parser.parse_args()
    collect(args.folder,args.private)
