# SPDX-License-Identifier: GPL-3.0-or-later
"""M1GM v1–3. A geometry record is useful only with its own immutable M1SP sample."""
from dataclasses import dataclass, replace
from hashlib import sha256
from pathlib import Path
import struct
import zlib

import numpy as np

from replay import (ATTACHED, AVATAR, CONTROL, ENABLED, PROJECTOR, RIGGED, UNKNOWN,
                    History, decode, require)

VERTEX = np.dtype([(name,kind,n) for name,kind,n in (
    ('position','<f4',3),('normal','<f4',3),('uv','<f4',2),
    ('joints','<u4',4),('weights','<f4',4))])
VOLUME,BODY,CONTROLLER = 1,2,3
ISSUES = ('missing','invalid','no_pose','limit','coverage','unsupported')


@dataclass(frozen=True)
class Surface:
    base: tuple
    emissive: tuple
    metallic: float
    roughness: float
    alpha: int
    flags: int
    cutoff: float
    texture: int = 0
    uv: tuple = (1,1,0,0,0)
    pbr: bool = False
    pixels: object = None

    @classmethod
    def from_face(cls, f, pixels=None):
        # The legacy TE opacity can force blending independently of
        # texture component count. PBR has an explicit alpha policy.
        alpha = 1 if f[5] != 3 and f[13]<1 else f[6]
        return cls(f[10:14],f[14:17],f[17],f[18],alpha,f[7],f[8],f[3],f[19:24],f[5]==3,pixels)


@dataclass
class Part:
    vertices: np.ndarray
    indices: np.ndarray
    palette: np.ndarray
    material: Surface
    center: np.ndarray
    key: tuple
    face: int


@dataclass
class Camera:
    eye: np.ndarray
    at: np.ndarray
    left: np.ndarray
    up: np.ndarray
    fov: float
    near: float
    far: float

    @classmethod
    def main(cls, snap):
        views = [v for v,_ in snap.views if v[0]==0 and not v[1] & (1|2|4|8|128)]
        if not views:
            return None
        v = views[0]
        axes = np.array(v[5:14],float).reshape(3,3)
        require(0<v[14]<np.pi and 0<v[16]<v[17] and
                np.allclose(axes @ axes.T,np.eye(3),atol=.002),'invalid main camera')
        return cls(np.array(v[2:5]),*axes,v[14],v[16],v[17])


@dataclass
class Light:
    position: np.ndarray
    color: tuple
    radius: float


@dataclass
class Mesh:
    parent: tuple
    kind: int
    issues: int
    box: tuple
    expected: tuple
    parts: list
    geometry: str
    material: str
    pose: str


@dataclass
class Frame:
    scene: object
    meshes: dict
    camera: object
    lights: list

    @property
    def parts(self):
        return [part for mesh in self.meshes.values() for part in mesh.parts]

    def summary(self):
        parts = self.parts
        controls = [m for m in self.meshes.values() if m.kind==CONTROLLER]
        return dict(tick=self.scene.tick,objects=len(self.scene.items),meshes=len(self.meshes),
                    parts=len(parts),vertices=sum(len(p.vertices) for p in parts),
                    triangles=sum(len(p.indices)//3 for p in parts),points=len(self.lights),
                    controllers=len(controls),resolved=sum(not m.issues for m in controls),
                    skin_parts=sum(len(p.palette)>1 for p in parts),
                    textured_parts=sum(p.material.pixels is not None for p in parts),
                    missing_texture_parts=sum(bool(p.material.texture) and p.material.pixels is None
                                              for p in parts),
                    unknown_casters=sum(bool(o.flags&UNKNOWN) and o.point_caster
                                        for o in self.scene.items.values()),
                    uncertain_casters=sum(o.uncertain and o.point_caster for o in self.scene.items.values()),
                    absent_point_casters=sum(o.point_caster and s not in self.meshes
                                             for s,o in self.scene.items.items()),
                    issues={name:sum(bool(m.issues&(1<<i)) for m in self.meshes.values())
                            for i,name in enumerate(ISSUES)})


def skin(p, *, normals=False):
    """Double-precision CPU reference. Keep translations large until after blending."""
    v = p.vertices
    weights = v['weights'].astype(float)
    weights /= weights.sum(axis=1,keepdims=True)
    matrices = p.palette.astype(float)
    if len(matrices)==1:
        linear = matrices[0,:3,:3]
        xyz = v['position'] @ linear.T + matrices[0,:3,3]
    else:
        blend = np.zeros((len(v),3,4),float)
        for j in range(4):
            blend += matrices[v['joints'][:,j],:3]*weights[:,j,None,None]
        linear = blend[:,:,:3]
        xyz = np.einsum('ijk,ik->ij',linear,v['position'])+blend[:,:,3]
    if not normals:
        return xyz
    n = np.einsum('...ji,...j->...i',np.linalg.inv(linear),v['normal'])
    return xyz,n/np.maximum(np.linalg.norm(n,axis=1,keepdims=True),1.e-12)


class Cursor:
    def __init__(self,data):
        self.data = memoryview(data)
        self.at = 0

    def take(self,n):
        end = self.at+n
        require(0<=n and end<=len(self.data),'truncated mesh record')
        out = self.data[self.at:end]
        self.at = end
        return out

    def read(self,spec):
        codec = struct.Struct('<'+spec)
        return codec.unpack(self.take(codec.size))

    def finish(self):
        require(self.at==len(self.data),'trailing mesh data')


def floats(a):
    require(np.isfinite(a).all() and not np.any(a.view('<u4')==0x80000000),'noncanonical mesh float')


def read_mesh(r,scene,details,textures,streams,limits):
    slot,gen,parent,pgen,kind,issues = r.read('6I')
    obj = scene.items.get(slot)
    require(obj and obj.key==(slot,gen) and not issues & ~63,'wrong mesh owner or flags')
    require(kind==(CONTROLLER if obj.flags&CONTROL else BODY if obj.flags&AVATAR else VOLUME),
            'wrong geometry kind')
    require(bool(parent)==bool(pgen),'partial skeleton key')
    if parent:
        owner = scene.items.get(parent)
        require(owner and owner.key==(parent,pgen) and owner.flags&AVATAR and slot!=parent,
                'orphaned geometry')
        require(obj.parent==(parent,pgen) or (owner.flags&CONTROL and obj.parent==(0,0)),
                'conflicting skeleton')
    else:
        require(obj.parent==(0,0),'detached skeleton')
    box = np.frombuffer(r.take(24),'<f4')
    floats(box)
    require(np.all(box[:3]<=box[3:]),'reversed mesh bounds')
    count, = r.read('I')
    require(count<=len(scene.items) and (not count or kind==CONTROLLER),'unexpected link list')
    expected = tuple(r.read('2I') for _ in range(count))
    require(len(set(expected))==count and all(s and g for s,g in expected),'duplicate or null link')
    count, = r.read('I')
    require(count<=65536 and (not count if kind==CONTROLLER else count or issues),'missing mesh')
    trs,_,faces,joint_hash = details[slot]
    shape = sha256()
    surface = sha256()
    pose = sha256(struct.pack('<10f',*trs)+bytes.fromhex(joint_hash))
    parts,seen = [],set()
    for _ in range(count):
        face,n,ni,nm = r.read('4I')
        require(face not in seen and 0<n<=1048576 and 0<ni<=6291456 and ni%3==0 and 0<nm<=4096,
                'invalid mesh dimensions or duplicate face')
        seen.add(face)
        limits[0] -= n*64+ni*4
        require(limits[0]>=0,'excessive expanded geometry')
        number = r.read('I')[0] if streams is not None else 0
        if streams is not None:
            require(1<=number<=len(streams)+1,'invalid geometry reference')
        if number and number<=len(streams):
            vertices,indices = streams[number-1]
            require((n,ni)==(len(vertices),len(indices)),'mismatched geometry reference')
        else:
            vertex_data = r.take(n*64)
            vertices = np.frombuffer(vertex_data,VERTEX)
            packed = np.frombuffer(vertex_data,'<f4').reshape(n,16)
            floats(packed[:,:8])
            floats(packed[:,12:])
            indices = np.frombuffer(r.take(ni*4),'<u4')
            if number:
                streams.append((vertices,indices))
        palette = np.frombuffer(r.take(nm*64),'<f4').reshape(-1,4,4).transpose(0,2,1)
        floats(palette)
        require(np.all(palette[:,3,:]==[0,0,0,1]),'non-affine matrix')
        require(indices.max()<n and vertices['joints'].max()<nm,'mesh index out of bounds')
        weights = vertices['weights']
        require(np.all(weights>=0) and np.all(abs(weights.sum(1,dtype=float)-1)<=1.e-5),'bad weights')
        shape.update(struct.pack('<4I',face,n,ni,nm))
        shape.update(vertices)
        shape.update(indices)
        pose.update(palette.transpose(0,2,1))
        if kind==BODY:
            require(face & 0x80000000,'missing body convention')
            material = Surface((.52,.46,.39,1),(0,0,0),0,.8,0,2,.5)
        elif face<len(faces):
            f = faces[face]
            pixels,digest = textures.get(f[3],(None,b''))
            material = Surface.from_face(f,pixels)
            surface.update(struct.pack('<4Ii3I16f',*f))
            surface.update(digest)
        else:
            require(issues&16,'missing material')
            material = Surface((.5,.5,.5,1),(0,0,0),0,1,3,2,.5)
        part = Part(vertices,indices,palette,material,None,obj.key,face)
        xyz = skin(part)
        lo,hi = xyz.min(0),xyz.max(0)
        require(np.all(lo>=box[:3]-1.e-6) and np.all(hi<=box[3:]+1.e-6),'nonconservative skin bounds')
        part.center = (lo+hi)*.5
        parts.append(part)
    r.finish()
    pose.update(repr(expected).encode())
    return slot,Mesh((parent,pgen),kind,issues,tuple(map(float,box)),expected,parts,
                     shape.hexdigest(),surface.hexdigest(),pose.hexdigest())


def unpack(census,payload):
    details = {}
    scene = decode(census,details=details)
    r = Cursor(payload)
    magic,version,tick,length,crc,count = r.read('4s5I')
    require(magic==b'M1GM' and version in (1,2,3) and tick==scene.tick and length==len(census)
            and zlib.crc32(census)==crc and count<=len(scene.items),'geometry/census mismatch')
    textures = {}
    if version>=2:
        layers, = r.read('I')
        require(layers<=1024 and (version==3 or layers),'invalid texture count')
        for _ in range(layers):
            block = r.take(4+64*64*4)
            token, = struct.unpack_from('<I',block)
            require(token and token not in textures and zlib.crc32(block)==r.read('I')[0],
                    'invalid texture record')
            textures[token] = (np.frombuffer(block[4:],'u1').reshape(64,64,4),sha256(block).digest())
    streams = [] if version==3 else None
    limits = [2<<30]  # 1.5 GiB expanded volume streams plus inline body data
    meshes = {}
    last = 0
    for _ in range(count):
        size,crc = r.read('2I')
        record = r.take(size)
        require(zlib.crc32(record)==crc,'mesh checksum')
        slot,mesh = read_mesh(Cursor(record),scene,details,textures,streams,limits)
        require(slot>last,'duplicate or unordered payload')
        last = slot
        meshes[slot] = mesh
    r.finish()
    links = {}
    for slot,m in meshes.items():
        links.setdefault(m.parent,set()).add(scene.items[slot].key)
    for slot,m in meshes.items():
        if m.kind!=CONTROLLER or m.issues:
            continue
        require(m.expected and set(m.expected)==links.get(scene.items[slot].key),'incomplete linkset')
        children = [meshes[k] for k,_ in m.expected]
        require(all(c.kind==VOLUME and not c.issues and c.parts for c in children),'incomplete children')
        boxes = np.array([c.box for c in children])
        require(m.box==tuple(boxes[:,:3].min(0))+tuple(boxes[:,3:].max(0)),'control bounds')
    lights,items = [],{}
    for slot,obj in scene.items.items():
        trs,light,_,_ = details[slot]
        if obj.lights and not obj.flags&PROJECTOR:
            lights.append(Light(np.array(trs[:3]),light[:3],light[6]))
        m = meshes.get(slot)
        if m is None:
            # Unknown or absent geometry may never authorize an empty page.
            items[slot] = replace(obj,flags=obj.flags|UNKNOWN) if obj.point_caster else obj
            continue
        flags = obj.flags | UNKNOWN if m.issues else obj.flags & ~UNKNOWN
        if m.kind==CONTROLLER and not m.issues:
            flags &= ~ENABLED  # retain the pose dependency, never draw a second body
        body = sha256(repr((obj.body,m.geometry,m.material,m.pose,m.issues,m.parent)).encode()).hexdigest()
        # A white fallback lets the diagnostic draw. It cannot certify
        # the coverage of a cutout or a transmitting surface.
        missing_alpha = any(p.material.alpha in (1,2) and p.material.texture
                            and p.material.pixels is None for p in m.parts)
        items[slot] = replace(obj,flags=flags,box=m.box if not m.issues else obj.box,
                              parent=m.parent,body=body,uncertain=obj.uncertain or missing_alpha)
    scene = replace(scene,items=items)
    return Frame(scene,meshes,Camera.main(scene),lights)


def load(path):
    path = Path(path)
    companion = path.with_suffix('.m1g')
    require(path.suffix=='.m1' and companion.is_file(),'missing M1GM companion')
    require(companion.stat().st_size<=(512<<20),'excessive geometry payload')
    return unpack(path.read_bytes(),companion.read_bytes())


class Revisions:
    """Membership is decided from the prior state. Erase both sides of any transfer."""
    def __init__(self):
        self.history = History(point_shadows=True)
        self.previous = {}
        self.static = set()

    def advance(self,frame):
        scene = frame.scene
        reset,events = self.history.publish(scene)
        versions = {scene.items[k].key:(m.geometry,m.material,m.pose) for k,m in frame.meshes.items()}
        changed = [key for key in versions if key in self.previous]
        edits = [sum(versions[k][i]!=self.previous[k][i] for k in changed) for i in range(3)]
        self.previous = versions
        eligible = {x.key for x in scene.items.values() if x.point_caster and not x.parent[0] and
                    not x.uncertain and not x.flags&(ATTACHED|RIGGED|UNKNOWN|AVATAR|CONTROL)
                    and scene.tick-self.history.version[x.key[0]]>=2}
        moved = self.static^eligible
        # On promotion the pose and both footprints are identical. History
        # emits neither side of an unchanged caster. Retire the overlay too.
        for key in sorted(eligible-self.static):
            x = scene.items[key[0]]
            events.append(('old','caster',key,scene.origin,x.box))
            events.append(('new','caster',key,scene.origin,x.box))
        self.static = eligible
        return dict(reset=reset,geometry=edits[0],material=edits[1],pose=edits[2],
                    static=len(eligible),transfers=len(moved),events=len(events)),(reset,events)
