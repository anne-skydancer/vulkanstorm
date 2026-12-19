# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a shadow-only person from captured joint transforms. No viewer or GPU."""
import argparse
from dataclasses import dataclass
from functools import cache
from pathlib import Path
import struct
import xml.etree.ElementTree as ET
import zlib

import numpy as np
from replay import AVATAR, CONTROL, NO_POSE, Reader, parse, require
from room import BODY, Cursor
from schedule_demand import axes

SKELETON = Path(__file__).resolve().parents[3]/'indra/newview/character/avatar_skeleton.xml'


class PoseReader(Reader):
    def __init__(self, data, target):
        super().__init__(data)
        self.target, self.key, self.trs, self.pose = target, None, None, []

    def get(self, fmt):
        out = super().get(fmt)
        if fmt == '4I':
            self.key = out[:2]
        if self.key == self.target:
            if fmt == '10f':
                self.trs = out
            if fmt == 'ii10f':
                self.pose.append(out)
        return out


@cache
def hierarchy():
    nodes = []
    def visit(parent, index):
        for bone in parent.findall('bone'):
            child = len(nodes)
            nodes.append((bone.attrib['name'][1:], index, np.fromstring(bone.attrib['end'], sep=' ')))
            visit(bone, child)
    visit(ET.parse(SKELETON).getroot(), -1)
    require(len(nodes) == 133, 'unexpected skeleton')
    return nodes


def body_record(path, tick, key, census):
    # The outer M1SP transform lacks the animated skeleton root. Seek past
    # unrelated records. Only the classic body palette provides that anchor.
    with path.open('rb') as f:
        def read(fmt):
            codec = struct.Struct('<'+fmt)
            data = f.read(codec.size)
            require(len(data) == codec.size, 'missing body packet')
            return codec.unpack(data)
        magic, version, number, length, crc, count = read('4s5I')
        require(magic == b'M1GM' and version == 3 and tick == number and length == len(census)
                and crc == zlib.crc32(census), 'unpaired body and pose packets')
        f.seek(read('I')[0]*(8+64*64*4), 1)
        for _ in range(count):
            size, crc = read('2I')
            require(56 <= size <= 512 << 20, 'bad record size')
            if read('2I') != key:
                f.seek(size-8, 1)
                continue
            f.seek(-8, 1)
            packet = f.read(size)
            require(len(packet) == size and zlib.crc32(packet) == crc, 'bad body checksum')
            return packet
    raise ValueError('missing body root')


def anchor(packet, key):
    # In body_source.h the classic mesh owns each stream (no shared
    # geometry references). Skip vertex and index bytes without decoding.
    r = Cursor(packet)
    require(r.read('6I') == (*key, 0, 0, BODY, 0), 'incomplete classic body')
    r.take(24)
    require(r.read('I')[0] == 0, 'unexpected body links')
    roots = {}
    for _ in range(r.read('I')[0]):
        face, n, ni, nm, stream = r.read('5I')
        require(stream and n and ni and nm, 'bad body part')
        r.take(64*n+4*ni)
        matrices = r.take(64*nm)
        if face in (0x80000003, 0x80000004):  # upper and lower body
            roots[face] = np.frombuffer(matrices, '<f4', 16).reshape(4,4).T.astype(float)
    r.finish()
    require(len(roots) == 2, 'missing body palette')
    a, b = roots.values()
    require(np.array_equal(a,b) and np.array_equal(a[3], [0,0,0,1])
            and np.allclose(a[:3,:3].T @ a[:3,:3], np.eye(3), atol=1e-5)
            and np.linalg.det(a[:3,:3]) > 0, 'invalid rigid root')
    return a


def rotation(q):
    require(abs(np.dot(q,q)-1) < 1e-4, 'invalid joint orientation')
    return np.array(axes(q)).T * [1,1,-1]


@dataclass
class Joint:
    p: np.ndarray
    r: np.ndarray
    s: np.ndarray
    end: np.ndarray


def joints(folder, tick, key, centre):
    path = Path(folder)/'packets'/f'{tick}.m1'
    reader = PoseReader(path.read_bytes(), key)
    scene = parse(reader)
    item = scene.items[key[0]]
    require(scene.tick == tick and item.key == key and item.flags & AVATAR and not item.flags & (CONTROL|NO_POSE),
            'invalid avatar pose')
    matrix = anchor(body_record(path.with_suffix('.m1g'), tick, key, reader.data), key)
    # The item rotation differs from the animated root (see verify below).
    # Correct its translation and take the measured root rotation directly.
    base = np.asarray(reader.trs[:3])
    offset = matrix[:3,3] - base
    require(np.linalg.norm(offset[:2]) < .001 and abs(offset[2]) < 1., 'unexpected root displacement')
    root = Joint(base-centre+offset, matrix[:3,:3], np.ones(3), np.zeros(3))
    result = {}
    for i, ((name, parent, end), bone) in enumerate(zip(hierarchy(), reader.pose, strict=True)):
        require(bone[:2] == (i, parent), 'unexpected bone ordering or ancestry')
        prev = root if parent < 0 else result[hierarchy()[parent][0]]
        # LLXformMatrix::update scales the offset by the immediate parent
        # only. Joint scales do not compound down the chain.
        p = prev.p + prev.r @ (prev.s * bone[2:5])
        r = prev.r @ rotation(bone[5:9])
        s = np.array(bone[9:])
        result[name] = Joint(p, r, s, p+r@(s*end))
    return result


def unit(v):
    size = np.linalg.norm(v)
    require(size > 1e-6, 'collapsed proxy axis')
    return v/size


class Shape:
    """Closed, overlapping tapered shells. Only the opaque silhouette is meaningful."""
    def __init__(self):
        self.vertices, self.triangles, self.count = [], [], 0

    def loft(self, rings, sides=12):
        # Rotating cross sections use the articulated joint frame, avoiding
        # discontinuous axis choices when a limb passes through vertical.
        p, u, v = np.moveaxis(np.asarray(rings), 1, 0)
        t = 2*np.pi*np.arange(sides)/sides
        circles = p[:,None,:]+np.cos(t)[:,None]*u[:,None,:]+np.sin(t)[:,None]*v[:,None,:]
        verts = np.vstack((circles.reshape(-1,3), p[0], p[-1]))
        start = self.count
        self.vertices.append(verts)
        self.count += len(verts)
        ids = np.arange(start, self.count-2).reshape(-1,sides)
        nxt = np.roll(ids,-1,axis=1)
        for a,b,c in [(ids[:-1],nxt[:-1],ids[1:]), (nxt[:-1],nxt[1:],ids[1:]),
                      (nxt[0],ids[0],np.full(sides,self.count-2)),
                      (ids[-1],nxt[-1],np.full(sides,self.count-1))]:
            self.triangles.append(np.column_stack((a.ravel(),b.ravel(),c.ravel())))
        return verts

    def shaft(self, a, b, profile):
        d = b.p-a.p
        side = unit(np.cross(d, a.r[:,0]))
        front = unit(np.cross(side,d))
        self.loft([(a.p+d*t+front*shift, front*depth, side*width)
                   for t,shift,depth,width in profile])

    def hand(self, pose, side):
        w = pose['Wrist'+side]
        fingers = [[pose['Hand'+name+str(i)+side] for i in (1,2,3)]
                   for name in ('Thumb','Index','Middle','Ring','Pinky')]
        palm = np.mean([f[0].p for f in fingers[1:]],axis=0)
        across = unit(fingers[1][0].p-fingers[-1][0].p)
        normal = unit(np.cross(palm-w.p,across))
        self.loft([(w.p+t*(palm-w.p), across*width, normal*depth) for t,width,depth in
                   [(-.18,.020,.015),(.15,.032,.020),(.68,.043,.022),(1,.042,.016),(1.12,.032,.009)]],10)
        for i,(proximal,middle,tip) in enumerate(fingers):
            radius = (.015,.011,.011,.010,.009)[i]
            rings = []
            for joint, point, scale in [(proximal,proximal.p,1.15), (middle,middle.p,.97),
                                        (tip,tip.p,.87), (tip,tip.end,.6)]:
                axis = unit(joint.end-joint.p)
                u = joint.r[:,0]
                rings.append((point,u*(radius*scale),unit(np.cross(axis,u))*(radius*scale)))
            self.loft(rings, 7)

    def shoe(self, pose, side):
        ankle, foot, toe = (pose[name+side] for name in ('Ankle','Foot','Toe'))
        x,y,z = ankle.r.T
        length = (toe.p-ankle.p)@x
        depth = -(foot.p-ankle.p)@z
        require(length > .05 and depth > .02, 'unsupported shoe proportions')
        # Heel, arch, ball and toe in the posed ankle frame. The shoe
        # reference is centred laterally at the lowest part of its sole.
        rings = []
        for t, width, top, bottom in [(-.39,.015,-.20,-.77),(-.32,.036,-.02,-.94),
                                     (-.15,.045,.09,-.94),(.03,.046,.16,-.76),
                                     (.26,.052,.04,-.70),(.49,.062,-.25,-.87),
                                     (.72,.067,-.42,-.94),(.91,.055,-.52,-.94),(1,.025,-.60,-.86)]:
            mid = ankle.p+t*length*x+.5*(top+bottom)*depth*z
            rings.append((mid,y*width,z*(.5*(top-bottom)*depth)))
        v = self.loft(rings)
        low = v[v[:,2].argmin()]
        result = low - y*((low-ankle.p)@y)
        result[2] = low[2]
        return result


def build(pose):
    shape = Shape()
    # The torso bends at both the waist and chest. Each ring specifies
    # height, forward offset and front/lateral radii in that bone's frame.
    profiles = [
        ('Pelvis', [(-.195,-.009,.063,.113),(-.156,-.009,.103,.171),(-.101,-.010,.136,.198),
                    (-.042,-.010,.141,.201),(.021,.002,.122,.180)]),
        ('Torso', [(-.020,.016,.115,.158),(.043,.023,.104,.133),(.104,.023,.102,.127)]),
        ('Chest', [(-.060,.019,.106,.133),(.004,.020,.116,.147),(.070,.032,.122,.162),
                   (.124,.021,.111,.168),(.169,.001,.097,.174),(.203,-.006,.082,.166),
                   (.229,-.008,.065,.114),(.252,-.006,.048,.061)])]
    rings = []
    for name, profile in profiles:
        joint = pose[name]
        x,y,z = joint.r.T
        for dz,dx,depth,width in profile:
            rings.append((joint.p+dz*z+dx*x, depth*x, width*y))
    shape.loft(rings,16)
    shape.shaft(pose['Neck'], pose['Head'],
                [(-.30,0,.057,.063),(.10,0,.050,.053),(.8,0,.043,.049),(1.4,0,.054,.054)])
    head = pose['Head']
    x,y,z = head.r.T
    shape.loft([(head.p+z*dz+x*dx,x*depth,y*width) for dz,dx,depth,width in
                [(-.047,.080,.027,.030),(-.028,.054,.073,.054),(.003,.040,.093,.069),
                 (.038,.031,.111,.083),(.071,.026,.113,.091),(.103,.020,.106,.092),
                 (.143,.019,.092,.080),(.166,.015,.066,.059),(.181,.012,.030,.026)]],16)
    feet = []
    for side in ('Left','Right'):
        shoulder, elbow, wrist, hip, knee, ankle = (
            pose[name+side] for name in ('Shoulder','Elbow','Wrist','Hip','Knee','Ankle'))
        shape.shaft(shoulder, elbow, [
            (-.22,.000,.023,.027),(-.16,.003,.055,.051),(.00,.007,.070,.066),
            (.20,.009,.067,.059),(.43,.012,.056,.052),(.69,.007,.050,.046),
            (.95,.000,.041,.039),(1.08,-.003,.034,.032),(1.14,0,.018,.018)])
        shape.shaft(elbow, wrist, [
            (-.12,.000,.025,.024),(.02,.001,.043,.040),(.22,.003,.046,.045),
            (.42,.004,.042,.041),(.70,.004,.032,.034),(.97,.002,.025,.030),(1.06,0,.020,.024)])
        shape.hand(pose,side)
        shape.shaft(hip, knee, [
            (-.13,-.018,.068,.064),(.01,-.021,.096,.090),(.21,-.022,.109,.098),
            (.38,-.010,.101,.091),(.55,.000,.089,.082),(.77,.005,.073,.070),
            (.98,.000,.062,.060),(1.07,-.003,.049,.048),(1.12,0,.031,.030)])
        shape.shaft(knee, ankle, [
            (-.10,-.005,.044,.043),(.02,-.007,.062,.059),(.16,-.016,.063,.058),
            (.32,-.026,.067,.063),(.48,-.028,.064,.060),(.66,-.018,.052,.047),
            (.88,-.012,.040,.036),(1,-.005,.039,.037),(1.08,0,.026,.026)])
        feet.append(shape.shoe(pose,side))
    vertices = np.ascontiguousarray(np.concatenate(shape.vertices),dtype='f4')
    triangles = np.ascontiguousarray(np.concatenate(shape.triangles),dtype='u4')
    feet = np.array(feet,dtype='f4')
    require(np.isfinite(vertices).all() and np.isfinite(feet).all() and triangles.max() < len(vertices),
            'invalid proxy')
    return vertices, triangles, feet


def person(folder,tick,key,centre):
    """Return local positions, indices and left/right sole contacts for the recorded pose."""
    return build(joints(folder,tick,key,np.asarray(centre,dtype=float)))



def verify(folder):
    """Offline only. Compare six complete classic bodies and their independently skinned landmarks."""
    from room import skin, unpack
    from schedule_triangles import assignments

    angles, offsets, eyes, soles, extents = [], [], [], [], []
    for tick,key,bounds,_ in assignments(folder):
        path = folder/'packets'/f'{tick}.m1'
        raw = path.read_bytes()
        reader = PoseReader(raw,key)
        parse(reader)
        centre = (np.array(bounds[:3])+bounds[3:])*.5
        vertices, triangles, feet = person(folder,tick,key,centre)
        require(2000 <= len(triangles) <= 6000 and vertices.dtype == feet.dtype == np.float32
                and triangles.dtype == np.uint32 and feet.shape == (2,3), 'unexpected person layout')
        # A closed shell has exactly one reverse edge for every directed edge.
        a,b,c = vertices[triangles].transpose(1,0,2)
        require(np.linalg.norm(np.cross(b-a,c-a),axis=1).min() > 0, 'collapsed proxy triangle')
        edges = triangles.ravel().astype('u8')
        nxt = np.roll(triangles,-1,axis=1).ravel().astype('u8')
        require(np.array_equal(np.sort(edges*len(vertices)+nxt), np.sort(nxt*len(vertices)+edges)),
                'open proxy shell')
        pose = joints(folder,tick,key,centre)
        frame = unpack(raw,path.with_suffix('.m1g').read_bytes())
        parts = {part.face & 0x7fffffff:part for part in frame.meshes[key[0]].parts}
        body = np.concatenate([skin(p)-centre for p in parts.values()])
        root = parts[3].palette[0].astype(float)
        delta = root[:3,:3] @ rotation(reader.trs[3:7]).T
        angles.append(np.degrees(np.arccos(np.clip(.5*(np.trace(delta)-1),-1,1))))
        offsets.append(root[2,3]-reader.trs[2])
        for i,side in enumerate(('Left','Right')):
            eyes.append(np.linalg.norm(parts[5+i].palette[0,:3,3]-centre-pose['Eye'+side].p))
        for mesh, index, name in [(1,2,'Head'),(3,9,'WristLeft'),(3,14,'WristRight'),
                                  (4,1,'Pelvis'),(4,4,'AnkleRight'),(4,8,'AnkleLeft')]:
            joint = pose[name]
            # The captured float quaternion chain and these double matrix
            # products accumulate slightly different rounding at wrists.
            require(np.allclose(parts[mesh].palette[index,:3,:3], joint.r*joint.s,
                                rtol=0, atol=32*np.finfo('f4').eps),
                    'articulation differs from independently captured palette')
        soles.append(abs(feet[:,2].min()-body[:,2].min()))
        extents.extend(abs(np.array([vertices.min(0),vertices.max(0)])-[body.min(0),body.max(0)]).ravel())
    require(len(angles) == 6 and max(eyes) < .001 and max(soles) < .003 and max(extents) < .02,
            'unexpected floor, landmark or body bounds drift')
    print('Six poses,',len(vertices),'vertices,',len(triangles),'triangles each')
    print('Missing root correction (min/max)', np.round([min(offsets),max(offsets)],6), 'm,',
          np.round([min(angles),max(angles)],3), 'degrees')
    print('Max error in mm for eye centres, lowest sole and body bounds',
          np.round(np.array([max(eyes),max(soles),max(extents)])*1000,3))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    verify(parser.parse_args().folder)
