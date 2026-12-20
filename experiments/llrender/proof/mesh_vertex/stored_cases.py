# SPDX-License-Identifier: GPL-3.0-or-later
"""Prepare paired placements, one stored geometry slice and two CPU writer references."""
from collections import defaultdict
from typing import NamedTuple

import numpy as np

import cases
from driver import require, ROWS
import fixtures
import oracle as o
import real_faces
import skin


class Item(NamedTuple):
    name: str
    location: object
    vertices: np.ndarray
    indices: np.ndarray
    placements: list


def generated(faces):
    for place in cases.PLACEMENTS:
        for look in cases.LOOKS:
            for face in faces:
                yield face,place,look
    # Extra fan fixtures use wide elements across the routing boundary.
    for n in (255,256,257):
        a = np.arange(n)*2*np.pi/n
        pos = np.column_stack((np.cos(a),np.sin(a),np.zeros((n,2)))).astype('f4')
        idx = np.column_stack((np.zeros(n-2),np.arange(1,n-1),np.arange(2,n))).astype('u4').ravel()
        face = fixtures.Face(f'wide{n}',pos,np.tile(np.array([0,0,1,0],'f4'),(n,1)),
                             np.tile(np.array([1,0,0,1],'f4'),(n,1)),pos[:,:2],idx)
        for place in ('thin','bindMirror'):
            yield face,place,'planarMaterial'


def sampled(faces):
    looks = list(cases.LOOKS)
    for i,face in enumerate(faces):
        names = ('ordinary','thin','mirror','distant') if face.weights is None else ('bind','bindMirror')
        yield face, names[i%len(names)], looks[i%len(looks)]


def source(face,weights):
    v = np.zeros(len(face.positions),o.VERTEX)
    v['position'],v['normal'],v['tangent'] = face.positions,face.normals,face.tangents
    v['uv'][:,0] = face.uv
    if weights is not None:
        v['weights'] = weights
    return v


def diagnose(faces, dlls, db):
    # Keep both face writers and the strict store honest on the raw input.
    count = rejected = 0
    for face in faces:
        bad = ~np.isfinite(face.tangents[:,:3]).all(axis=1)
        if not bad.any():
            continue
        shade = np.zeros((len(face.positions),12),'f4')
        shade[:,:4],shade[:,4:8],shade[:,8:10] = face.normals,face.tangents,face.uv
        try:
            db.put(face.asset.to_bytes(16,'little'),face.lod,face.face,face.revision,
                   face.positions,shade,face.weights,face.indices)
        except RuntimeError as err:
            if str(err) != 'nonfinite mesh':
                raise
            rejected += 1
        else:
            raise AssertionError('store admitted nonfinite tangents')
        f,_ = cases.placement(dlls[0],'ordinary','pbr',0)
        f['normal'] = f['position'] = np.eye(4,dtype='f4').ravel()
        for dll in dlls:
            raw,_,_ = o.evaluate(dll,f,source(face,face.weights),face.indices)
            require(np.array_equal(bad,~np.isfinite(raw['tangent'][:,:3]).all(axis=1)),
                    'nonfinite directions changed')
        count += int(bad.sum())
    require(count==101 and rejected==29 and not any(db.stats().values()),'raw control failed')
    return count,rejected


def populate(gl, db, inputs, viewer):
    groups = defaultdict(list)
    assets = {}
    unused = padding = wide = 0
    for seed,(face,place,look) in enumerate(inputs,1):
        rigged = place.startswith('bind')
        n = len(face.positions)
        if isinstance(face,real_faces.Face):
            key = face.asset,face.lod,face.face,face.revision
            w = face.weights
        else:
            # Reuse a generated mesh across all passive moves and edits.
            # Rigged fixtures in part 1 synthesize a distinct bind per seed.
            identity = (face.name,seed if rigged else 0)
            ordinal = assets.setdefault(identity,len(assets)+1)
            key = (1<<127)+ordinal,0,0,1
            w = skin.weights(n) if rigged else None
        require(rigged == (w is not None),'weight schema')
        v = source(face,w)
        # GL_POINTS in the comparison. Preserve every original index in order
        # and append any unreferenced vertices, padding only this probe tail.
        idx = face.indices
        missing = np.setdiff1d(np.arange(n,dtype=idx.dtype),idx)
        if len(missing):
            extra = -len(missing)%3
            unused += len(missing)
            padding += extra
            idx = np.concatenate((idx,np.resize(missing,len(missing)+extra)))
        wide += int(idx.itemsize==4)
        f,mat = cases.placement(viewer,place,look,seed)
        other,mat2 = cases.placement(viewer,place,look,seed+7)
        other['textureIndex'] = f['textureIndex']
        if rigged:
            # One decoded skin, different instance colours. The bind shape
            # belongs to the stored geometry, not to an individual wearer.
            other['position'],other['normal'] = f['position'],f['normal']
        bound = o.bind(viewer,f,v) if rigged else v
        pos = np.ascontiguousarray(bound['position'])
        shade = np.zeros((n,12),'f4')
        shade[:,:4],shade[:,4:8],shade[:,8:10] = bound['normal'],bound['tangent'],face.uv
        origin = np.column_stack((v['position'],v['normal'])) if rigged else None
        def put():
            return db.put(key[0].to_bytes(16,'little'),*key[1:],pos,shade,w,idx,original=origin,
                          upload=lambda r:gl.install(r,pos,shade,w,idx,origin))
        first = put()
        writes = gl.writes
        hit = put()
        require(not hit.fresh and first.id==hit.id and writes==gl.writes,
                'duplicate publication')
        page = (first.page,rigged,idx.itemsize)
        route = 'instance' if n>=gl.lib.threshold() else 'pull'
        groups[page,route].append(Item(f'{place}/{look}/{face.name}',first,v,idx,[(f,mat),(other,mat2)]))
    return groups,dict(unreferenced_vertices=unused,probe_padding=padding,wide_meshes=wide)


def chunks(items):
    part = []
    points = 0
    for item in items:
        if part and (len(part)>=256 or points+len(item.indices)>65000):
            yield part
            part,points = [],0
        part.append(item)
        points += len(item.indices)
    if part:
        yield part


class Batch:
    def __init__(self,key,items,viewer,firestorm):
        self.key = key
        self.names = []
        n = 2*len(items)
        # Row 0 is a guard. Reverse placement order to exercise the ID stream
        # independently of the material, view and mesh indices.
        self.order = np.r_[0,np.arange(n,0,-1)].astype('u4')
        self.rows = np.zeros((n+1,ROWS,4),'f4')
        self.placement = np.zeros((n+1,13,4),'f4')
        self.view = np.zeros((n+1,27,4),'f4')
        self.look = np.zeros((n+1,11,4),'f4')
        self.mesh = np.zeros((1+len(items),4),'u4')
        for a in (self.rows,self.placement,self.view,self.look):
            a[0] = np.nan
        private = [np.full((1,2),np.nan,'f4')]
        offset = 1
        verts,indices,reference = [],[],[]
        instanced,pulled = [],[]
        cursor = base = first = 0
        for mesh,item in enumerate(items,1):
            v,idx,r = item.vertices,item.indices,item.location
            self.mesh[mesh] = r.vertex,len(v),r.index,len(idx)
            instanced.append((len(idx),2,r.index,r.vertex,2*mesh-1))
            for f,matrices in item.placements:
                self.names.append(item.name)
                j = len(self.names)
                if cursor-base+len(v)>65536:
                    base = cursor
                old,rebased,prep = o.evaluate(viewer,f,v,idx,cursor-base)
                fs,fsidx,_ = o.evaluate(firestorm,f,v,idx,cursor-base)
                require(np.array_equal(old.view('u4'),fs.view('u4')),item.name+' CPU writer divergence')
                require(np.array_equal(rebased,fsidx) and
                        np.array_equal(rebased,idx.astype('i4')+(cursor-base)),item.name+' index mismatch')
                require(np.all(old['color']==prep['color']) and np.all(old['glow']==prep['glow']),
                        item.name+' packed colour')
                row = cases.record(f,matrices,prep)
                self.rows[j] = row
                camera = 1 + j%n
                material = 1 + (j-2)%n
                self.view[camera,:24], self.view[camera,24:] = row[:24],row[45:48]
                place = self.placement[self.order[j]]
                place[:7],place[7:11],place[11,:3] = row[24:31],row[24:28],f['scale']
                place[12].view('u4')[:] = mesh,material,camera,0
                look = self.look[material]
                look[:4],look[4:9] = row[32:36],row[37:42]
                look[9].view('u4')[:] = prep['color'],prep['glow'],f['flags'],f['textureIndex']
                if f['bump']:
                    look[10].view('u4')[0] = offset
                    private.append(o.bump(viewer,f,v))
                    offset += len(v)
                verts.append(cases.stream(old))
                indices.append(rebased)
                reference.append((len(idx),1,first,base,j))
                pulled.append((len(idx),1,r.index,0,j))
                first += len(idx)
                cursor += len(v)
        self.bump = np.vstack(private)
        self.vertices = np.vstack(verts)
        self.indices = np.concatenate(indices)
        self.reference_commands = np.asarray(reference,'u4')
        self.commands = {'instance':np.asarray(instanced,'u4'),'pull':np.asarray(pulled,'u4')}
        self.draw_ids = np.repeat(np.arange(n),self.reference_commands[:,0].astype(int))
