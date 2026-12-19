# SPDX-License-Identifier: GPL-3.0-or-later
"""Conservative receiver exclusion for unknown attachments without drawing their meshes."""
import time

import composite_caster as caster
import numpy as np
from replay import require

PITCH = 544


def bind_boxes(parts):
    # Asset work. Store one bind-space AABB per part and influencing joint.
    # Skin weights are positive and normalized. Every resulting point is
    # inside the union's bounding box because the box is convex.
    assets = []
    for p,offset,k in parts:
        if k=='body' or caster.route(p.material)!='unresolved':
            continue
        v = p.vertices
        require(np.all(v['weights']>=0) and (v['weights'].sum(axis=1)>0).all(),
                'invalid skin for conservative bounds')
        idx,influence = np.nonzero(v['weights']>0)
        joints,remap = np.unique(v['joints'][idx,influence],return_inverse=True)
        lo = np.full((len(joints),3),np.inf)
        hi = -lo
        np.minimum.at(lo,remap,v['position'][idx])
        np.maximum.at(hi,remap,v['position'][idx])
        assets.append((p,offset,joints,(lo+hi)*.5,(hi-lo)*.5))
    return assets


def pose(assets,scene):
    # Per current pose. No skinning or projection per vertex. The original
    # skinned positions below are consumed solely by the independent check.
    centres,extents = [],[]
    for p,offset,joints,middle,half in assets:
        transforms = p.palette[joints,:3].astype(float)
        basis = transforms[:,:,:3]
        delta = transforms[:,:,3]-scene.centre
        x = np.einsum('ijk,ik->ij',basis,middle)+delta
        e = np.einsum('ijk,ik->ij',abs(basis),half)
        lo,hi = (x-e).min(0)-.0001,(x+e).max(0)+.0001
        check = scene.v[offset:offset+len(p.vertices)]
        require((lo<=check).all() and (hi>=check).all(),'loose skin escaped joint bounds')
        centres.append((hi+lo)*.5)
        extents.append((hi-lo)*.5)
    return np.array(centres),np.array(extents)


def excluded(lamp,q,boxes):
    # Diagnostic CPU implementation. Conservative bounds in guarded face
    # space, expanded for physical sample offsets and cubic support. A near
    # crossing excludes the entire affected face. Retain all six face IDs.
    start = time.perf_counter_ns()
    centres,extents = boxes
    excluded = np.zeros(len(q),bool)
    for layer,face in enumerate(lamp.faces.astype(float)):
        indices = np.flatnonzero(q[:,3]==layer)
        if not len(indices):
            continue
        basis = face[1:,:3]
        xyz = (centres-face[0,:3])@basis.T
        radii = extents@abs(basis.T)
        low,high = xyz-radii,xyz+radii
        near,far = face[0,3],face[3,3]
        visible = ((high[:,2]>=near)&(low[:,2]<=far)&
                   (low[:,:2]<=high[:,2:]).all(1)&(high[:,:2]>=-high[:,2:]).all(1))
        if not visible.any():
            continue
        a,b = low[visible],high[visible]
        if (a[:,2]<=near).any():
            excluded[indices] = True
            continue
        x0 = np.minimum(a[:,:2]/a[:,2:],a[:,:2]/b[:,2:])
        x1 = np.maximum(b[:,:2]/a[:,2:],b[:,:2]/b[:,2:])
        left,bot = np.floor((x0+1)*(PITCH/2)-3).clip(0,PITCH).astype(int).T
        right,top = np.ceil((x1+1)*(PITCH/2)+3).clip(0,PITCH).astype(int).T
        # Range additions followed by two prefix sums avoid testing every
        # receiver against every projected box.
        delta = np.zeros((PITCH+1,PITCH+1),np.int32)
        for y,x,change in [(bot,left,1),(top,right,1),(bot,right,-1),(top,left,-1)]:
            np.add.at(delta,(y,x),change)
        delta.cumsum(0,out=delta)
        delta.cumsum(1,out=delta)
        x,y = np.floor(q[indices,:2]+.5).astype(int).T
        excluded[indices] = delta[y,x]!=0
    return excluded,(time.perf_counter_ns()-start)*1.e-6
