# SPDX-License-Identifier: GPL-3.0-or-later
"""Local classic-body control for the standalone room renderer.

Read the packaged LLM meshes in place. Use their base shape and the XML
rest skeleton with an optional elbow rotation. No resident data, morph
deltas or baked textures enter this test. The colours identify parts.
"""
from pathlib import Path
import xml.etree.ElementTree as ET

import numpy as np

from replay import require
from room import Part, Surface, VERTEX, skin


CHARACTER = Path(__file__).resolve().parents[3]/'indra/newview/character'
REGIONS = ('hairMesh','headMesh','eyelashMesh','upperBodyMesh','lowerBodyMesh',
           'eyeBallLeftMesh','eyeBallRightMesh','skirtMesh')


def skeleton(origin,elbow):
    """Reconstruct world frames and base-only inverse bind offsets separately."""
    origin = np.asarray(origin,dtype=float)
    require(origin.shape==(3,) and np.isfinite(origin).all() and np.isfinite(elbow),'body pose')
    root = np.eye(4)
    root[:3,3] = origin
    world,offset,ancestor = {'mRoot':root},{'mRoot':np.zeros(3)},{}
    def visit(node,parent,base):
        for bone in node.findall('bone'):
            name = bone.attrib['name']
            def vector(field):
                return np.fromstring(bone.attrib[field],sep=' ')
            require(name not in world and np.all(vector('rot')==0) and np.all(vector('scale')==1),
                    'unexpected skeleton or non-identity rest rotation/scale')
            local = np.eye(4)
            local[:3,3] = vector('pos')
            if name=='mElbowLeft':
                c,s = np.cos(elbow),np.sin(elbow)
                local[1:3,1:3] = ((c,-s),(s,c))
            world[name] = world[parent] @ local
            ancestor[name] = base
            original = bone.attrib['support']=='base'
            offset[name] = offset[base]+vector('pivot') if original else offset[base]
            visit(bone,name,name if original else base)
    visit(ET.parse(CHARACTER/'avatar_skeleton.xml').getroot(),'mRoot','mRoot')
    return world,offset,ancestor


def source(entry,reference=None):
    data = (CHARACTER/entry.attrib['file_name']).read_bytes()
    require(data[:24]==b'Linden Binary Mesh 1.0\0\0','unknown LLM format')
    at = 24
    def read(dtype,count):
        nonlocal at
        out = np.frombuffer(data,dtype,count,at)
        at += out.nbytes
        return out
    def size():
        return int(read('<u2',1)[0])
    weighted,detail = read('u1',2)
    position = read('<f4',3)
    rotation = read('<f4',3)
    read('u1',1)  # Maya rotation order
    scale = read('<f4',3)
    require(np.all(rotation==0) and np.all(scale==1),'unexpected mesh transform')
    if reference is None:
        n = size()
        vertices = np.zeros(n,VERTEX)
        vertices['position'] = read('<f4',n*3).reshape(n,3)
        vertices['normal'] = read('<f4',n*3).reshape(n,3)
        read('<f4',n*3)  # binormals
        vertices['uv'] = read('<f4',n*2).reshape(n,2)
        if detail:
            read('<f4',n*2)
        vertices['weights'][:,0] = 1
        if weighted:
            value = read('<f4',n)
            require(np.all((value>=0)&(value<15)),'bad classic weight')
            first = np.floor(value)
            vertices['joints'][:,0] = first
            vertices['joints'][:,1] = np.minimum(np.ceil(value),14)
            vertices['weights'][:,1] = value-first
            vertices['weights'][:,0] -= vertices['weights'][:,1]
    indices = read('<u2',size()*3).astype('<u4')
    require(len(indices)>0,'empty mesh')
    if reference is None:
        names = [name.split(b'\0',1)[0].decode('ascii') for name in read('S64',size())] if weighted else []
    else:
        # A lower LOD has only its own triangles. Index the parent's streams.
        original,_,names,_ = reference
        vertices = original[:int(indices.max())+1]
    require(indices.max()<len(vertices),'bad face index')
    return vertices,indices,names,position


def parts(origin=(0.,0.,0.), *, elbow=0., lod=0):
    """Return eight room.Part objects. +X faces forward. Elbow angle in radians."""
    require(isinstance(lod,int) and 0<=lod<=5,'LOD outside fixture range')
    world,offset,ancestor = skeleton(origin,elbow)
    groups = ET.parse(CHARACTER/'avatar_lad.xml').findall('mesh')
    out = []
    for i,region in enumerate(REGIONS):
        levels = sorted((m for m in groups if m.attrib['type']==region),key=lambda m:int(m.attrib['lod']))
        entry = levels[min(lod,len(levels)-1)]
        reference = None
        if 'reference' in entry.attrib:
            require(entry.attrib['reference']==levels[0].attrib['file_name'],'unexpected LOD link')
            reference = source(levels[0])
        vertices,indices,names,position = source(entry,reference)
        if names:
            require(set(names)<=ancestor.keys(),'unknown joint')
            order = []
            for name,parent in ancestor.items():
                if name in names:
                    if not order or order[-1]!=parent:
                        order.append(parent)
                    order.append(name)
            palette = np.stack([world[name] for name in order])
            for matrix,name in zip(palette,order):
                matrix[:3,3] -= matrix[:3,:3] @ offset[name]
        else:
            require(i in (5,6),'unexpected rigid body part')
            palette = world['mEyeLeft' if i==5 else 'mEyeRight'][None].copy()
            palette[0,:3,3] += position
        require(0<len(palette)<=15 and vertices['joints'].max()<len(palette),'invalid palette index')
        require(np.all(vertices['weights'].sum(1)==1),'weight sum')
        color = (.03,.10,.17,1) if i in (0,2,7) else (.15,.45,.58,1)
        material = Surface(color,(0,0,0),0,.8,0,2,.5)
        part = Part(vertices,indices,palette.astype('<f4'),material,None,(1,1),0x80000000|i)
        xyz = skin(part)
        require(np.isfinite(xyz).all(),'invalid pose')
        part.center = (xyz.min(0)+xyz.max(0))*.5
        out.append(part)
    return out


def verify():
    entries = ET.parse(CHARACTER/'avatar_lad.xml').findall('mesh')
    require(len(entries)==31 and len({m.attrib['file_name'] for m in entries})==29,'asset inventory')
    sizes = [len(set(m.attrib['lod'] for m in entries if m.attrib['type']==r)) for r in REGIONS]
    require(sizes==[6,5,1,5,5,2,2,5],'LOD coverage')
    levels = [parts(lod=i) for i in range(max(sizes))]
    rest = levels[0]
    require([len(p.palette) for p in rest]==[3,3,2,15,9,1,1,9],'palette lengths')
    require(rest[3].vertices['joints'].max()==14,'upper body must exercise index 14')
    posed = parts(elbow=.8)
    for i,(before,after) in enumerate(zip(rest,posed)):
        delta = np.linalg.norm(skin(after)-skin(before),axis=1)
        if i==3:
            require(delta.max()>.15 and np.all(delta[before.vertices['position'][:,1]<0]==0),
                    'elbow movement or isolation')
        else:
            require(not delta.any(),'pose escaped the upper body')
    return dict(files=29,entries=31,triangles_per_lod=[sum(len(p.indices)//3 for p in level)
                                                    for level in levels],largest_joint_index=14)


if __name__=='__main__':
    print('PASS',verify())
