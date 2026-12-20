# SPDX-License-Identifier: GPL-3.0-or-later
"""Cross every LLVolume face with placements, camera tilts and material paths."""
import numpy as np

from driver import require, ROWS, STRIDE
import oracle as o
import skin

# Translation, signed scale and view tilt. A rig's transform is its local
# bind shape, with the translation into the region supplied by the palette.
PLACEMENTS = {
    'ordinary': ((28.25,69.1,23.94), (1.38,1.43,1.01), .22),
    'thin': ((128.21,64.12,3576.234), (30.5,49,.01), 1.14),
    'mirror': ((155.89,17.4,3500.25), (-.854,15.3,1.34), .81),
    'distant': ((63519.7,-57812.2,4095.1), (12.27,5.91,.73), .09),
    'bind': ((.11,-.09,.73), (.92,.72,1.3), .16),
    'bindMirror': ((-.51,.35,.17), (-1.3,1.11,1.6), 1.19),
}
# Flags, bump code. PBR transforms belong to the subsequent material stage.
LOOKS = {
    'raw': (0,0), 'plain': (0,0), 'alpha': (o.ALPHA,0),
    'pbr': (o.PBR,0), 'material': (o.MATERIAL,0),
    'specular': (o.MATERIAL | o.SPECULAR,0),
    'animated': (o.ANIMATED,0), 'animatedMaterial': (o.MATERIAL | o.ANIMATED,0),
    'planar': (o.PLANAR,0), 'planarPBR': (o.PLANAR | o.PBR,0),
    'planarMaterial': (o.PLANAR | o.MATERIAL,0), 'planarAnimated': (o.PLANAR | o.ANIMATED,0),
    'bumpSun': (0,1), 'bumpMoon': (0,2), 'bumpNoTexture': (0,1),
    'bumpPlanar': (o.PLANAR,7),
    'bumpAnimated': (o.ANIMATED,2),
    'materialRaw': (o.MATERIAL,0), 'materialNormalOnly': (o.MATERIAL,0),
}


def transform(x, z, scale, translation):
    a,b,c,d = np.cos(x),np.sin(x),np.cos(z),np.sin(z)
    m = np.eye(4,dtype=np.float32)
    m[:3,:3] = np.array([[c,-d*a,d*b],[d,c*a,-c*b],[0,b,a]]) * scale
    m[:3,3] = translation
    return m


def camera(dll, center, angle, yaw, distance):
    v = transform(angle,yaw,1,0)
    v[:3,3] = -v[:3,:3] @ center - (0,0,distance)
    p = np.array([[1.2401,0,.0682,0],[0,2.117,-.162,0],
                  [0,0,-1.00013,-.100006],[0,0,-1,0]],'f4')
    vp, normal = o.matrices(dll,v,p)
    return v, p, vp, normal


def placement(dll, name, look, seed):
    translation, scale, angle = PLACEMENTS[name]
    flags, bump = LOOKS[look]
    rigged = name.startswith('bind')
    f = np.zeros((),o.FACE)
    f['flags'] = flags | (o.RIGGED if rigged else 0)
    f['scale'] = np.abs(scale)
    m = transform(.273 + seed*.023, .017 - seed*.113, scale, translation)
    f['position'] = m.T.ravel()
    f['normal'] = np.linalg.inv(m).ravel()
    f['animation'] = transform(0, .471, (.652,1.47,1), (.151,-.024,0)).T.ravel()
    f['sun'] = [.213,-.61,-.763 if look == 'bumpMoon' else .763]
    f['moon'] = [-.442,.312,.841]
    f['width'],f['height'],f['discard'] = (0,0,0) if look == 'bumpNoTexture' else (128,256,1)
    f['bump'] = bump
    f['shiny'] = seed%4
    f['color'] = [((seed*19)%256)/255,.314,.661,.743]
    f['glow'] = ((seed*67)%256)/255
    f['textureIndex'] = seed%32 if seed%3 else 255
    uv = f['transform']
    uv['scale'] = [[-1.11,1.08],[1.82,-.851],[.79,4.145]]
    uv['offset'] = [[.17,-.41],[.12,.33],[-.81,.419]]
    uv['rotation'] = [.382,-1.98,.856]
    if look in ('raw','materialRaw'):
        uv['scale'],uv['offset'],uv['rotation'] = 1,0,0
    if look == 'materialNormalOnly':
        uv['scale'][::2],uv['offset'][::2],uv['rotation'][::2] = 1,0,0
    center = (128,64,3576.87) if rigged else translation
    view = camera(dll,center,angle,.17,6.7)
    light = camera(dll,center,-.41,angle,9.28)
    return f, (*view[:3], *light[:3], view[3])


def record(f, matrices, prepared):
    row = np.zeros((ROWS,4),'f4')
    row[:24] = np.vstack([mat.T for mat in matrices[:6]])
    row[24:28] = f['position'].reshape(4,4)
    row[28:32] = prepared['normal'].reshape(4,4)
    row[32:36] = f['animation'].reshape(4,4)
    row[36,:3],row[36,3] = f['scale'],f['flags']
    row[37,:3],row[38,:3] = prepared['cosine'],prepared['sine']
    uv = f['transform']
    if not int(f['flags']) & o.PBR:
        row[37,3] = sum(1 << i for i in range(3) if np.any(uv['scale'][i] != 1)
                        or np.any(uv['offset'][i]) or uv['rotation'][i] != 0)
    row[38,3] = f['bump']
    row[39:42,:2],row[39:42,2:] = uv['scale'],uv['offset']
    row[42,:3],row[43,:3] = prepared['rayS'],prepared['rayT']
    row[44,:2].view('u4')[:] = prepared['color'],prepared['glow']
    row[45:48,:3] = matrices[6].T
    return row


def stream(v):
    raw = np.zeros((len(v),STRIDE//4),'f4')
    for i,attr in enumerate(['position','normal','tangent','weights']):
        raw[:,4*i:4*i+4] = v[attr]
    raw[:,16:22] = v['uv'].reshape(len(v),6)
    raw[:,28:30].view('u4')[:] = np.column_stack([v['color'],v['glow']])
    return raw


class Batch:
    def __init__(self, faces, viewer, firestorm, fast):
        count = len(faces)*len(LOOKS)*len(PLACEMENTS)
        self.rows = np.zeros((1+count,ROWS,4),'f4')
        self.rows[0] = np.nan  # first command deliberately starts at baseInstance 1
        self.commands = np.zeros((count,5),'u4')
        self.names = []
        source, reference, local, rebased = [], [], [], []
        self.fast = {}
        base, first = 0,0
        for place in PLACEMENTS:
            rigged = place.startswith('bind')
            for look in LOOKS:
                for face in faces:
                    name = f'{place}/{look}/{face.name}'
                    index = len(self.names) + 1
                    self.names.append(name)
                    f, matrices = placement(viewer, place, look, index)
                    v = np.zeros(len(face.positions),o.VERTEX)
                    v['position'],v['normal'],v['tangent'] = face.positions,face.normals,face.tangents
                    v['uv'][:,0] = face.uv
                    if rigged:
                        v['weights'] = skin.weights(len(v))
                    # Preserve the original index order, including duplicates.
                    # Append a point for any otherwise unobserved vertex.
                    missing = np.setdiff1d(np.arange(len(v),dtype='u2'),face.indices)
                    indices = np.concatenate((face.indices,missing))
                    old, idx, prepared = o.evaluate(viewer,f,v,indices,base)
                    fs, fsidx, _ = o.evaluate(firestorm,f,v,indices,base)
                    relaxed, _, _ = o.evaluate(fast,f,v,indices,base)
                    require(np.array_equal(idx,fsidx) and np.array_equal(idx,indices.astype('i4')+base),
                            f'{name}: rebased index mismatch')
                    require(np.array_equal(old.view('u4'),fs.view('u4')), f'{name}: 7.2.5 divergence')
                    for attr in old.dtype.names:
                        diff = np.count_nonzero(old[attr].view('u4') != relaxed[attr].view('u4'))
                        if diff:
                            self.fast[attr] = self.fast.get(attr,0)+diff
                    require(np.all(old['color']==prepared['color']) and np.all(old['glow']==prepared['glow']),
                            f'{name}: packed byte mismatch')
                    self.rows[index] = record(f, matrices, prepared)
                    mesh = o.bind(viewer,f,v) if rigged else v
                    raw = stream(mesh)
                    raw[:,20:24],raw[:,24:28] = v['position'],v['normal']
                    raw[:,28:32] = v['tangent']
                    if f['bump']:
                        raw[:,18:20] = o.bump(viewer,f,v)
                    reference.append(stream(old))
                    source.append(raw)
                    local.append(indices)
                    rebased.append(idx)
                    self.commands[index-1] = len(indices),1,first,base,index
                    base += len(v)
                    first += len(indices)
        self.vertices,self.source = np.vstack(reference), np.vstack(source)
        self.indices,self.local = np.concatenate(rebased), np.concatenate(local)
        self.reference_commands = self.commands.copy()
        self.reference_commands[:,3] = 0
        self.draw_ids = np.repeat(np.arange(count),self.commands[:,0].astype(int))
        self.rigged = (self.rows[self.draw_ids+1,36,3].astype(int) & o.RIGGED) != 0

    def draw(self, gl, code, *, candidate=True, rows=None):
        if candidate:
            return gl.draw(code,self.source,self.local,self.commands,
                           self.rows if rows is None else rows,candidate=True)
        return gl.draw(code,self.vertices,self.indices,self.reference_commands,self.rows,candidate=False)
