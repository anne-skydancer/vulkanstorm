# SPDX-License-Identifier: GPL-3.0-or-later
"""Indexed M4 fixtures. Only the public diver can be reconstructed without private packets."""
import json
import struct
from pathlib import Path
import numpy as np

import scene_replay as diver
from vectors import check


def normalized(v):
    lengths = np.linalg.norm(v, axis=1, keepdims=True)
    return np.divide(v, lengths, out=np.zeros_like(v), where=lengths > 1e-12)


def vertices(xyz, normals, uv, colour, weight=0):
    # The fixture has one UV channel. Keep a supplied tangent and sign
    # separate from the position and the two-joint weight.
    v = np.zeros((len(xyz), 20), '<f4')
    v[:, :3], v[:, 3], v[:, 4:7], v[:, 8:10], v[:, 12:16] = xyz, weight, normals, uv, colour
    n = v[:, 4:7]
    n[np.linalg.norm(n, axis=1)<.01] = (0,0,1)
    axis = np.zeros_like(n)
    axis[:,1] = 1
    axis[np.abs(n[:,1])>.98] = (0,0,1)
    v[:,16:19], v[:,19] = normalized(np.cross(axis,n)), 1
    return v


def quad(p,dx,dy):
    n = np.cross(dx,dy)
    uv = np.asarray([[0,0],[1,0],[1,1],[0,1]])
    xyz = p+uv[:,0:1]*dx+uv[:,1:2]*dy
    return vertices(xyz,n/np.linalg.norm(n),uv,1),[0,1,2,0,2,3]


def room():
    # Keep both perforated shades off the camera rays. The original
    # floor-side cutout alone missed the recorded wearer completely.
    masks = [quad([1.13,-1.54,.72],[1.3,0,0],[0,2.52,0]),
             quad([1.322,1.35,2.05],[.224,0,0],[0,.264,0]),
             quad([-.876,.854,-2.412],[.192,0,0],[0,.228,0])]
    sheets = (np.vstack([v for v,_ in masks]),
              np.concatenate([np.array(t)+4*j for j,(_,t) in enumerate(masks)]))
    # Facing walls, floor, perforated sheets, two overlapping panes.
    return [
        quad([-9,-2,-6.5],[18,0,0],[0,9,0]),
        quad([9,-2,6.5],[-18,0,0],[0,9,0]),
        quad([-6,-1.56,4],[12,0,0],[0,0,-8]),
        sheets,
        quad([-.10,-1.37,1.42],[1.48,0,0],[0,1.08,0]),
        quad([.52,-1.44,.95],[1.22,0,0],[0,1.12,0])
    ]


def public():
    actor = diver.geometry()
    beauty = []
    for first,count in actor.draws[1:3]:
        ix = np.array(actor.indices[first:first+count])
        ids,index = np.unique(ix,return_inverse=True)
        a = np.array(actor.vertices)[ids]
        mesh = vertices(a[:,:3],a[:,4:7],a[:,8:10],a[:,12:16],a[:,3])
        beauty.append((mesh,index))
    # A separate reduced bind mesh. Each triangle retains its skin weights.
    import proxy_reduce
    reduced = []
    for (v,ix),goal in zip(beauty,(1900,220),strict=True):
        t,_ = proxy_reduce.simplify(v[:,:3],ix.reshape(-1,3),[len(ix)//3],goal,'sloppy')
        ids,index = np.unique(t,return_inverse=True)
        reduced.append((v[ids,:4],index))
    for phase in (0.,.2,.4,.6,.8,1.):
        joints = diver.pose(phase)[1][8:14].copy()
        joints[[2,5],3] += 5
        yield joints,beauty,reduced


def private(folder):
    # Split the wearer at the original body/attachment boundary. Pose data
    # is already skinned. No captured vertices, identifiers or pixels go
    # into the evidence report.
    import proxy_fitted_self as fitted
    crowd = fitted.crowd
    expected = json.loads(fitted.TARGET.read_bytes())['selection']
    hashes = json.loads(crowd.rpt.TARGET.read_bytes())['poses']
    cache = {}
    for (tick,key,box,_),row,source in zip(crowd.tr.st.assignments(folder),expected,hashes,strict=True):
        path = folder/'packets'/f'{tick}.m1'
        root = crowd.body.anchor(crowd.body.body_record(path.with_suffix('.m1g'),tick,key,path.read_bytes()),key)
        front,left,up = root[:3,:3].T
        parts = []
        xyz,_,nonzero,coverage,digest = crowd.tr.st.geometry(folder,tick,key,box,
            on_part=lambda p,i,k: parts.append((p,i,k=='body')))
        check(coverage['complete_linked_geometry'] and tick==row['tick'] and
              digest==source['geometry_sha256'], 'recording mismatch')
        xyz = ((xyz-.5*(np.asarray(box[:3])+box[3:])) @ np.stack([-left,up,front],axis=1)).astype('f4')
        beauty,reduced = [],[]
        for classic in (True,False):
            raw,fit = [],[]
            count = 0
            for part,offset,body in parts:
                if body!=classic or part.material.base[3]==0:
                    continue
                raw.append(part.indices.reshape(-1,3)+np.uint32(offset))
                chosen,_,_ = fitted.selection(part,body,cache)
                if chosen is None or (not classic and count+len(chosen)>fitted.CAP):
                    continue
                fit.append(chosen+np.uint32(offset))
                count += len(chosen)
            check(count==row['classic_triangles' if classic else 'attachment_triangles'],'proxy drift')
            v,t = crowd.compact(xyz,np.vstack(raw))
            n = np.zeros_like(v)
            for batch in np.array_split(t,16):
                a,b,c = v[batch].transpose(1,0,2)
                face = np.cross(b-a,c-a)
                for k in range(3):
                    np.add.at(n,batch[:,k],face)
            beauty.append((vertices(v,normalized(n),v[:,:2]+.5,1),t))
            v,t = crowd.compact(xyz,np.vstack(fit))
            reduced.append((np.column_stack((v,np.zeros(len(v)))),t))
        check(sum(np.size(t)//3 for _,t in beauty)==int(nonzero.sum()), 'omitted captured triangles')
        yield np.tile(np.eye(3,4),(2,1)),beauty,reduced


def generate(path,folder=None):
    rows = []
    with Path(path).open('wb') as out:
        def put(v,indices):
            t = np.asarray(indices,'<u4').ravel()
            check(len(t)%3==0 and len(t)>0 and t.max()<len(v) and np.isfinite(v).all(), 'malformed mesh')
            out.write(struct.pack('<II',len(v),len(t)))
            out.write(np.asarray(v,'<f4').tobytes())
            out.write(t.tobytes())
            return len(t)//3
        out.write(struct.pack('<II',0x4d495831,6))
        for mesh in room():
            put(*mesh)
        for joints,beauty,reduced in (private(Path(folder)) if folder else public()):
            out.write(np.asarray(joints,'<f4').tobytes())
            b = [put(*v) for v in beauty]
            r = [put(*v) for v in reduced]
            check(sum(r)<sum(b),'no reduction')
            rows.append(dict(visible_triangles=b,proxy_triangles=r))
    check(len(rows)==6,'incomplete pose sequence')
    return rows
