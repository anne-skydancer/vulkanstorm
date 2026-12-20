# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay a private one-shot M5 wearer caster in an offscreen GL context.

python -B experiments/llrender/proof/proxy_silhouette.py --capture "$file"
python -B experiments/llrender/proof/proxy_silhouette.py --self-test

The local PNG and JSON go under .fixture-tmp/m01/silhouette-<digest prefix>.
Keep both private. Each projection is a different synthetic lamp and plane.
The floor is inferred from the lowest referenced vertex. No room, visible
mesh, material opacity, actual light position or wearer facing is captured.
"""
import argparse
import contextlib
import hashlib
import io
import json
import os
from pathlib import Path
import struct
import tempfile
from unittest.mock import patch

import numpy as np
from PIL import Image, ImageDraw, ImageFont

import proxy_gpu_test as gpu
from replay import require

HEADER = struct.Struct('<12I')
MAGIC = 0x3143354d
LIMIT = 524288
MASKS = ('visibleMask', 'transparentMask', 'unverifiedMask', 'classicMask', 'substituteMask')
WIDTH, FULL, DETAIL = 468, 492, 262


def decode(raw):
    require(len(raw) >= HEADER.size, 'short wearer header')
    magic, nv, ni, body, first, visible, transparent, unknown, classic, substitute, worn, unfitted = HEADER.unpack_from(raw)
    require(magic == MAGIC and 0 < nv <= LIMIT and 0 < ni <= LIMIT and body <= ni and
            not (ni % 3 or body % 3) and len(raw) == HEADER.size + nv*12 + ni*4, 'invalid wearer sizes')
    require((visible | transparent) <= 255 and not (visible & transparent or classic & substitute or
            (classic | substitute | unknown) & ~visible or substitute & ~0x1a), 'invalid caster masks')
    require((body or not (classic | substitute)) and bool(worn) == (body < ni), 'invalid caster split')
    v = np.frombuffer(raw, '<f4', nv*3, HEADER.size).reshape(-1, 3).astype(float)
    ids = np.frombuffer(raw, '<u4', ni, HEADER.size+nv*12)
    require(np.isfinite(v).all() and np.abs(v).max() <= 1048576 and
            int(ids.min()) >= first and int(ids.max()) < first+nv, 'invalid position or index')
    ids = (ids - np.uint32(first)).reshape(-1, 3)
    # Compact only unused vertices. Keep the two original index ranges intact.
    used, remap = np.unique(ids.ravel(), return_inverse=True)
    v = v[used]
    lo, hi = v.min(axis=0), v.max(axis=0)
    v -= [(lo[0]+hi[0])/2, (lo[1]+hi[1])/2, lo[2]]
    require((hi-lo).max() > .001, 'collapsed geometry')
    meta = dict(zip(MASKS, (visible, transparent, unknown, classic, substitute)))
    meta.update(vertices=nv, referenced_vertices=len(used), body_triangles=body//3,
                worn_triangles=(ni-body)//3, worn_faces=worn, unfitted_faces=unfitted)
    return v, remap.reshape(-1, 3).astype('u4'), meta


def projection(v, view):
    # Two orthogonal wall views and an oblique lamp aimed at the floor.
    # Transform both the geometry and all receiver probes to the +Z light
    # frame used in proxy_gpu_test. Keep metres for the receiver bias.
    h = v[:, 2].max()
    size = max(np.ptp(v, axis=0).max(), .1)
    if view == 2:
        p = v
        lamp = np.array([0., -1.6*size, 2.1*size])
        forward = -lamp/np.linalg.norm(lamp)
        basis = np.array([[1.,0.,0.], [0.,-forward[2],forward[1]], forward])
        plane = 0.
    else:
        p = v[:, (0,2,1) if view == 0 else (1,2,0)].copy()
        if view == 1:
            p[:,2] *= -1
        p[:,1] -= .5*h
        lamp = np.array([0., 0., p[:,2].min()-.87*size])
        basis = np.eye(3)
        plane = p[:,2].max()+.2*size
    local = (p-lamp)@basis.T
    axial = local[:,2]
    require(axial.min() > gpu.N and np.max(np.abs(local[:,:2])/axial[:,None]) < .94,
            'caster outside synthetic light face')
    # Central projection onto a physical wall or floor in plane coordinates.
    t = (plane-lamp[2])/(p[:,2]-lamp[2])
    uv = lamp[:2]+(p[:,:2]-lamp[:2])*t[:,None]
    lower = uv[v[:,2] <= min(.34, .18*h)]

    def panel(points, rows):
        lo, hi = points.min(0), points.max(0)
        centre = (hi+lo)/2
        step = 1.18*max((hi[0]-lo[0])/WIDTH, (hi[1]-lo[1])/rows, .12*size/rows)
        x,y = np.meshgrid(centre[0]+(np.arange(WIDTH)-(WIDTH-1)*.5)*step,
                          centre[1]-(np.arange(rows)-(rows-1)*.5)*step)
        rays = (np.column_stack([x.ravel(), y.ravel(), np.full(x.size,plane)])-lamp)@basis.T
        d = rays[:,2]
        # All geometry is safely inside the face. Receivers outside it see
        # no caster. Do not fetch a wrapped texel from the opposite edge.
        use = (d > gpu.N) & (np.abs(rays[:,:2]).max(1) <= d)
        xy = (gpu.SIDE-1)*.5 + (gpu.INTERIOR*.5)*rays[use,:2]/d[use,None]
        probes = np.column_stack([xy,np.zeros(len(xy)),d[use]]).astype('f4')
        return probes, use, float(step)

    return local, [panel(uv,FULL),panel(lower,DETAIL)]


def replay(device, v, tri, split, view):
    xyz, panels = projection(v, view)
    far = max(10., float(np.max(xyz[:,2]))+1., *(float(q[:,3].max())+1. for q,_,_ in panels))
    maps = {}
    error = 0.
    results = []
    for label, indices in [('all',tri), ('body',tri[:split]), ('worn',tri[split:])]:
        if not len(indices):
            maps[label] = [np.zeros_like(a) for a in maps['all']]
            continue
        if label != 'all' and len(indices) == len(tri):
            maps[label] = maps['all']
            continue
        # The harness uses its module far plane during both depth resolve
        # and the independent scalar check. The query takes it explicitly.
        with patch.object(gpu,'FAR',far):
            words = device.raster(xyz,indices)
            maps[label] = []
            for probes, use, _ in panels:
                light = device.query(probes,far=far)
                require(np.isfinite(light).all() and light.min() >= -1.e-6 and light.max() <= 1.000001,
                        'invalid visibility')
                expected = gpu.reference(words[None],probes[::113])
                error = max(error, float(np.max(np.abs(light[::113]-expected))))
                a = np.zeros(len(use),'f4')
                a[use] = np.clip(1.-light,0.,1.)
                maps[label].append(a.reshape(-1,WIDTH))
    require(error < 4.e-5, 'packed-map reference mismatch')
    for i, (_,use,step) in enumerate(panels):
        full,body,worn = (maps[k][i] for k in ('all','body','worn'))
        b,w = body>=.5,worn>=.5
        results.append(dict(receiver_mm_per_pixel=1000*step,probes=int(use.sum()),
                            shadow_pixels=int((full>=.5).sum()),body_only=int((b&~w).sum()),
                            worn_only=int((w&~b).sum()),both=int((b&w).sum()),
                            combined_vs_union=int(((full>=.5)!=(b|w)).sum())))
    return maps, dict(far_m=far, max_reference_error=error, full=results[0], lower=results[1])


def chart(data, meta, synthetic):
    # Paint the measured coverage at native receiver resolution. No image
    # interpolation, blur, or inferred edges are applied to the shadow.
    ink, muted, accent = '#142A3D','#4D6173','#126858'
    paper = np.array([236,241,245])
    colors = np.array([[24,42,62], [116,70,162], [0,122,116]])
    page = Image.new('RGB',(1516,1068),'white')
    pen = ImageDraw.Draw(page)
    def label(x,y,s,size=18,color=ink,bold=False):
        font = ImageFont.truetype('segoeuib.ttf' if bold else 'segoeui.ttf',size)
        pen.text((x,y),s,font=font,fill=color,anchor='lt')
    label(38,28,'Wearer shadow  /  '+('synthetic control' if synthetic else 'captured caster'),32,ink,True)
    label(38,79,f"{meta['body_triangles']:,} body triangles     {meta['worn_triangles']:,} worn triangles     "
          f"{meta['worn_faces']} fitted faces     {meta['unfitted_faces']} unfitted",19,muted)
    label(1044,37,'512 × 512    /    8 samples    /    4 reads',20,accent,True)
    titles = ['Wall   ·   lamp along +Y','Wall   ·   lamp along −X','Floor   ·   raised point light']
    for i,(maps,stats) in enumerate(data):
        x = 38+i*486
        label(x,122,titles[i],21,ink,True)
        for j,y in enumerate((158,709)):
            a = maps['all'][j][:,:,None]
            tone = colors[0]
            if j:
                b,w = maps['body'][1],maps['worn'][1]
                # Attribute differences by removing one stream at a time.
                # Preserve the measured combined opacity, including overlap.
                body = np.maximum(0.,a[:,:,0]-w)
                worn = np.maximum(0.,a[:,:,0]-b)
                divisor = np.maximum(np.maximum(a[:,:,0],body+worn),1.e-8)
                tone = colors[0]+(body/divisor)[:,:,None]*(colors[1]-colors[0]) + (worn/divisor)[:,:,None]*(colors[2]-colors[0])
            rgb = np.rint(paper*(1.-a)+tone*a).astype('u1')
            page.paste(Image.fromarray(rgb),(x,y))
        width = WIDTH*stats['lower']['receiver_mm_per_pixel']/10
        label(x,674,('Floor contact' if i==2 else 'Lower silhouette')+f'    /    {width:.0f} cm across',18,muted)
    for x,k,text in [(38,1,'Body contribution'),(308,2,'Worn contribution'),(582,0,'Shared coverage')]:
        pen.rectangle((x,992,x+17,1009),fill=tuple(map(int,colors[k])))
        label(x+28,992,text,17)
    label(888,992,'Lower panels resample the same maps at closer spacing.',17,muted)
    label(38,1031,'Synthetic lamps and flat receivers. Floor height is the lowest captured vertex. '
          'Body includes any substitutes. The visible outfit and its textures are not in the capture.',17,muted)
    return page


def fixture():
    # Index origin is deliberately nonzero. Coordinates exercise rebasing
    # at altitude and independent positions for the two shoes.
    vertices, indices = [], []
    def box(x,y,z,dx,dy,dz):
        first = 739+len(vertices)
        for i in range(8):
            vertices.append([127+x+(i&1)*dx, 91+y+((i>>1)&1)*dy, 3576+z+((i>>2)&1)*dz])
        for a,b,c,d in ((0,1,3,2),(4,5,7,6),(0,1,5,4),(2,3,7,6),(0,2,6,4),(1,3,7,5)):
            indices.extend(first+k for k in (a,b,c,a,c,d))
    box(-.12,-.11,1.44,.24,.22,.29)
    box(-.20,-.11,.76,.4,.22,.7)
    for i in (-1,1):
        box(i*.285-.055,-.065,.8,.11,.13,.61)
        box(i*.13-.067,i*.07-.067,.065,.134,.134,.75)
    body = len(indices)
    for i in (-1,1):
        box(i*.13-.073,i*.07-.193,0,.146,.28,.112)
    box(-.255,-.142,.7,.51,.284,.39)
    header = HEADER.pack(MAGIC,len(vertices),len(indices),body,739,26,1,0,26,0,3,0)
    return header+np.array(vertices,'<f4').tobytes()+np.array(indices,'<u4').tobytes()


def main():
    parser = argparse.ArgumentParser(description=__doc__,formatter_class=argparse.RawDescriptionHelpFormatter)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--capture',type=Path)
    mode.add_argument('--self-test',action='store_true')
    args = parser.parse_args()
    if args.self_test:
        raw = fixture()
        for bad in (raw[:-1],bytes(4)+raw[4:],raw[:-4]+bytes(4),
                    raw[:HEADER.size]+struct.pack('<f',float('nan'))+raw[HEADER.size+4:]):
            try:
                decode(bad)
            except (RuntimeError, ValueError):
                continue
            raise AssertionError('malformed wearer accepted')
    else:
        require(args.capture.stat().st_size <= HEADER.size+16*LIMIT, 'oversized capture')
        raw = args.capture.read_bytes()
    v,tri,meta = decode(raw)
    digest = hashlib.sha256(raw).hexdigest()
    folder = gpu.TMP/('silhouette-'+digest[:16])
    folder.mkdir(parents=True,exist_ok=True)
    if args.self_test:
        (folder/'fixture.bin').write_bytes(raw)
    with patch.dict(os.environ,TEMP=str(gpu.TMP),TMP=str(gpu.TMP)), tempfile.TemporaryDirectory(dir=gpu.TMP) as tmp:
        src = gpu.stages(Path(tmp))
        with contextlib.redirect_stdout(io.StringIO()):
            device = gpu.Device(src)
        try:
            data = [replay(device,v,tri,meta['body_triangles'],i) for i in range(3)]
            report = dict(synthetic=args.self_test,capture_sha256=digest,geometry=meta,
                          gl=device.ctx['get_string'](0x1F02).decode(),interior=gpu.INTERIOR,
                          samples=len(device.locations),reads=4,threshold=.5,
                          scope='Synthetic wall and floor probes of one posed caster. Body includes any fallback. '
                                'Exclusive pixel counts use independent body and worn maps. The combined map can differ at edges.',
                          views=dict(zip(('wall_y','wall_minus_x','floor'),(r for m,r in data))))
        finally:
            device.close()
    if args.self_test:
        require(meta['body_triangles']==72 and meta['worn_triangles']==36 and
                all(s['full'][k] for m,s in data for k in ('body_only','worn_only','both')) and
                all(s['lower']['worn_only'] for m,s in data), 'synthetic silhouette lost coverage')
    chart(data,meta,args.self_test).save(folder/'silhouette.png')
    text = json.dumps(report,indent=2,allow_nan=False)+'\n'
    (folder/'summary.json').write_bytes(text.encode('ascii'))
    print(text,end='')


if __name__ == '__main__':
    main()
