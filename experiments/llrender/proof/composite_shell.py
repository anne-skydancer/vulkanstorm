# SPDX-License-Identifier: GPL-3.0-or-later
"""Fit closed attachment shells once. Repose their vertices from the current skeleton only."""
import argparse
from dataclasses import dataclass
from pathlib import Path

import coverage_person as body
import numpy as np
from replay import require


def attachment_samples(folder, scene):
    # This capture stores the classic body first. Verify its exact index
    # stream before removing it. Only referenced, nonzero-base-alpha
    # attachment positions in the full replay participate in the fit.
    path = Path(folder)/'packets'/f'{scene.tick}.m1'
    record = body.body_record(path.with_suffix('.m1g'),scene.tick,scene.key,path.read_bytes())
    cursor = body.Cursor(record)
    cursor.take(52)
    base = start = 0
    for _ in range(cursor.read('I')[0]):
        face,n,size,count,stream = cursor.read('5I')
        require(face & 0x80000000 and stream and size%3==0, 'unexpected classic body stream')
        cursor.take(n*64)
        ids = np.frombuffer(cursor.take(size*4),'<u4').reshape(-1,3)
        cursor.take(count*64)
        require(np.array_equal(ids+base,scene.indices[start:start+len(ids)]), 'body is not the first stream')
        base += n
        start += len(ids)
    cursor.finish()
    remaining = scene.indices[start:]
    require(start and len(remaining) and remaining.min()>=base and remaining.max()<len(scene.v),
            'missing or mixed attachment indices')
    return scene.v[np.unique(remaining)].astype(float)


@dataclass
class Segment:
    joint: str
    frame: np.ndarray
    length: float
    radii: tuple


def segments(pose):
    # Each longitudinal z-axis follows a bone in its local frame. x is
    # anterior on limbs and lateral on shoes. The radii only assign samples.
    def span(name,target,r0,r1):
        a,b = pose[name],pose[target]
        d = b.p-a.p
        z = body.unit(d)
        y = body.unit(np.cross(z,a.r[:,0]))
        return Segment(name,np.stack((np.cross(y,z),y,z)),np.linalg.norm(d),(r0,r1))

    yield Segment('Head',pose['Head'].r.T,.19,(.125,.125))
    yield span('Pelvis','Torso',.189,.150)
    yield span('Torso','Chest',.141,.163)
    yield span('Chest','Neck',.176,.132)
    for side in ('Left','Right'):
        yield span('Shoulder'+side,'Elbow'+side,.076,.056)
        yield span('Elbow'+side,'Wrist'+side,.055,.036)
        yield span('Wrist'+side,'HandMiddle2'+side,.048,.045)
        yield span('Hip'+side,'Knee'+side,.108,.070)
        yield span('Knee'+side,'Ankle'+side,.072,.052)
        ankle = 'Ankle'+side
        yield Segment(ankle,pose[ankle].r[:,[1,2,0]].T,.16,(.05,.05))


def partition(points, pose):
    spans = list(segments(pose))
    best = np.full(len(points),np.inf)
    owners = np.full(len(points),-1)
    for i,span in enumerate(spans):
        rel = points-pose[span.joint].p
        z = rel@span.frame[2]
        t = np.clip(z/span.length,0,1)
        radius = span.radii[0]*(1-t)+span.radii[1]*t
        if span.joint.startswith('Ankle'):
            # Both heels and toes can extend far below their ankle pivots.
            u,v = (rel@span.frame[:2].T).T
            score = np.where((abs(u)<.10) & (v<.04) & (v>-.27) & (z>-.13) & (z<.28),0.,np.inf)
        else:
            score = (np.einsum('ij,ij->i',rel,rel)-z*z+(z-span.length*t)**2)/radius**2
            if span.joint == 'Head':
                score[(z > -.087) & (score < 2.8)] = 0.
        better = score < best
        owners[better] = i
        best[better] = score[better]
    for i,span in enumerate(spans):
        local = (points[owners==i]-pose[span.joint].p)@span.frame.T
        if len(local):
            yield span,local


def loft(span, cloud):
    """Loft convex cross sections. Preserve concavity between successive rings."""
    # More axial samples for shoe contact and head profiles. The profiles
    # taper and change centre independently in the current joint frame.
    name = span.joint.removesuffix('Left').removesuffix('Right')
    rings,sides = dict(Head=(19,16), Pelvis=(15,14), Torso=(9,12), Chest=(16,14),
                       Shoulder=(9,10), Elbow=(8,10), Wrist=(8,10), Hip=(16,12),
                       Knee=(14,12), Ankle=(22,16))[name]
    lo,hi = cloud[:,2].min(),cloud[:,2].max()
    if name == 'Pelvis':
        # The lower thighs are free to separate. Never bridge the legs.
        lo = max(lo,-.16)
    if len(cloud)<rings*4 or hi-lo<.02:
        return None
    levels = np.linspace(lo,hi,rings)
    angles = np.arange(sides*2)*(np.pi/sides)
    normals = np.column_stack((np.cos(angles),np.sin(angles)))
    radial = normals[::2]
    cosine = np.maximum(radial@normals.T,1.e-7)
    contours = []
    for z in levels:
        points = cloud[abs(cloud[:,2]-z)<.66*(levels[1]-levels[0]),:2]
        if len(points)<6:
            continue
        # The mean of supporting points lies inside their convex hull.
        # Intersect radial lines with all its sampled supporting planes.
        support = points@normals.T
        mid = points[support.argmax(0)].mean(0)
        reach = support.max(0)-mid@normals.T
        if reach.min()<.0001:
            continue
        radius = np.min(reach/cosine,axis=1)
        ring = mid + radial*radius[:,None]
        contours.append(np.column_stack((ring,np.full(sides,z))))
    if len(contours)<2:
        return None
    end = np.mean([contours[0],contours[-1]],axis=1)
    v = np.vstack([*contours,end])
    ids = np.arange(len(v)-2).reshape(-1,sides)
    nxt = np.roll(ids,-1,axis=1)
    sides1 = np.stack((ids[:-1],nxt[:-1],ids[1:]),axis=-1).reshape(-1,3)
    sides2 = np.stack((nxt[:-1],nxt[1:],ids[1:]),axis=-1).reshape(-1,3)
    caps = np.vstack((np.column_stack((nxt[0],ids[0],np.full(sides,len(v)-2))),
                      np.column_stack((ids[-1],nxt[-1],np.full(sides,len(v)-1)))))
    return v@span.frame,np.vstack((sides1,sides2,caps))


class Shell:
    """One frozen, attachment-only template for the captured avatar."""
    def __init__(self, folder, scene):
        pose = body.joints(folder, scene.tick, scene.key, scene.centre)
        samples = attachment_samples(folder,scene)
        self.key = scene.key
        self.parts = []
        triangles = []
        count = 0
        for span,cloud in partition(samples,pose):
            result = loft(span,cloud)
            if result is None:
                continue
            v,tri = result
            joint = pose[span.joint]
            self.parts.append((span.joint,v@joint.r))
            triangles.append(tri+count)
            count += len(v)
        require(count>0, 'empty attachment fit')
        self.tri = np.ascontiguousarray(np.concatenate(triangles),dtype='u4')
        require(len(self.tri)<6000 and self.tri.max()<count, 'attachment triangle budget exceeded')

    def transform(self, pose):
        xyz = np.concatenate([local@pose[name].r.T + pose[name].p for name,local in self.parts])
        return np.ascontiguousarray(xyz,dtype='f4'),self.tri

    def pose(self, folder, scene):
        require(scene.key == self.key, 'unexpected avatar identity')
        return self.transform(body.joints(folder,scene.tick,scene.key,scene.centre))



def verify(folder):
    """Compare ground occupancy by tracing centre rays. No GPU or visibility filter."""
    import coverage_motion as motion
    import point_rays

    shell = None
    totals = np.zeros((2,6),dtype=np.int64)
    poses = 0
    for scene in motion.scenes(folder):
        if shell is None:
            shell = Shell(folder,scene)
            print('Attachment template',len(shell.parts),'shells,',len(shell.tri),'triangles',flush=True)
        v,tri = shell.pose(folder,scene)
        require(np.isfinite(v).all() and len(v)==tri.max()+1, 'incomplete shell')
        p,ix,feet = body.person(folder,scene.tick,scene.key,scene.centre)
        xy = scene.floorXY.reshape(-1,2)
        ground = np.column_stack((xy,np.full(len(xy),scene.height)))
        near = (np.min(np.sum((xy[:,None,:]-feet[:,:2])**2,axis=2),axis=1)<.1**2).reshape(scene.mask.shape)
        lights = [lamp.faces[0,0,:3] for lamp in scene.lights]
        for counts,mesh in zip(totals,(p[ix],np.concatenate((p[ix],v[tri])))):
            for lamp,test in zip(scene.lights,point_rays.blocked(mesh,lights,ground),strict=True):
                mask = lamp.valid & lamp.in_range
                a,b = lamp.blocked & mask, test.reshape(mask.shape) & mask
                counts += [(a|b).sum(),(a&b).sum(),a.sum(),b.sum(),(a&b&near).sum(),(a&near).sum()]
        poses += 1
    require(poses==6 and (totals[:,2]==111316).all(), 'changed centre-ray reference')
    for name,(union,overlap,truth,test,hits,foot) in zip(('Body','Body with shells'),totals):
        print(name, 'IoU %.3f%%, area %.3f%%, retained near soles %.3f%%' %
              (100*overlap/union,100*test/truth,100*hits/foot))
        print('Missed',truth-overlap,'excess',test-overlap,'of',truth,'blocked samples')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    verify(parser.parse_args().folder)
