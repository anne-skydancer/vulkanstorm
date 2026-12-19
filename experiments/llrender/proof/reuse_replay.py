# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay the viewer's rigged range selector on six complete poses under points or projectors."""
import argparse
from collections import Counter, defaultdict
import ctypes as C
from dataclasses import replace
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile

import triangle_repetition as rpt  # configure BLAS before importing NumPy
import numpy as np
from replay import require, sha
from room import skin
from room_gpu import Renderer, VERTICES, INDICES, COMMANDS, U, P

tr = rpt.tr
HEADER = tr.REPO/'indra/newview/llshadowranges.h'
BRIDGE = tr.HERE/'reuse_bridge.cpp'
TARGET = rpt.TARGET.with_name('reuse-replay.json')
PROJECTORS = rpt.TARGET.with_name('reuse-projectors.json')
METER = 'draws input skipped omitted fallback builds poses hits deferred spans'.split()


class Part(C.Structure):
    _fields_ = [('count',U),('vertices',U),('joints',U),
                ('positions',P),('weights',P),('indices',P),('palette',P)]


def build(tmp):
    dll = tmp/'reuse_bridge.dll'
    subprocess.run(['g++.exe','-std=c++20','-O3','-Wall','-Wextra','-Werror','-shared','-static',
                    '-I',HEADER.parent,BRIDGE,'-o',dll],cwd=tmp,check=True)
    lib = C.CDLL(str(dll))
    lib.replayRanges.argtypes = [C.POINTER(Part),U,U,P,U,U,P,P,U]
    lib.replayRanges.restype = lib.blockSize.restype = U
    return lib


def sources():
    return dict(header_sha256=sha(HEADER.read_bytes()),bridge_sha256=sha(BRIDGE.read_bytes()),
                python_sha256=sha(Path(__file__).read_bytes()))


def matrices(centre,faces):
    # Undo the packet rebase. The live culler receives absolute world-space
    # palettes and GL column-major matrices, with a guarded XY field of view.
    result = np.zeros((len(faces),2,4,4),'f4')
    for (view,proj),face in zip(result,faces.astype(float)):
        near,far = face[0,3],face[3,3]
        scale = np.linalg.norm(face[1:3,:3],axis=1)
        view[:2,:3] = face[1:3,:3]/scale[:,None]
        view[2,:3] = -face[3,:3]
        view[:3,3] = -view[:3,:3] @ (centre+face[0,:3])
        view[3,3] = 1
        proj[0,0],proj[1,1] = scale
        proj[2,2],proj[2,3],proj[3,2] = -(far+near)/(far-near),-2*near*far/(far-near),-1
    return np.ascontiguousarray(result.transpose(0,1,3,2))


def projector_faces(scene,bounds):
    # Match the wide face masks, authored narrow field of view and asymmetric
    # near limits in LLProjectorShadows::cell_volume and spot_matrices.
    vr = rpt.vr
    lo,hi = np.array(bounds).reshape(2,3)
    centre,half = (lo+hi)*.5,(hi-lo)*.5+vr.PAD
    groups = {'wide':[],'narrow':[]}
    counts = {k:Counter() for k in groups}
    for lamp in scene.lamps:
        if not (lamp.spot and lamp.nearby and math.dist(lamp.position,scene.eye)-lamp.radius<=vr.REACH):
            continue
        rot,(sx,sy,sz),fov = lamp.spot
        x,y,z = np.asarray(vr.axes(rot))
        ty = math.tan(fov*.5)
        tx = ty*sx/sy
        dist = .5*sy/ty
        origin = np.asarray(lamp.position)+z*(.5*sz-dist)-centre
        far = dist+1.5*lamp.radius
        basis = [(x,y,z)]
        if max(tx,ty)<=1.05:
            family = 'narrow'
            near = dist+.01
            volume_near = max(.001,dist)
        else:
            family = 'wide'
            if tx>1:
                basis.extend(((-z,y,x),(z,y,-x)))
            if ty>1:
                basis.extend(((x,-z,y),(x,z,-y)))
            tx = ty = rpt.SIDE/vr.CORE
            near = volume_near = max(.05,dist+.01)
        views = groups[family]
        start = len(views)
        for i,(right,up,front) in enumerate(basis):
            if vr.overlaps(-origin,half,front,right,up,tx,ty,volume_near,far):
                require(far>near,'empty projector frustum')
                views.append([(*origin,near),(*(right/tx),0),(*(up/ty),0),(*front,far)])
                counts[family].update(side_faces=int(i>0),oblique_faces=int(max(abs(front))<.9999))
        expected = vr.poses(lamp,[(centre,half)])['guarded_'+family]
        require(len(views)-start==expected,'projector face admission mismatch')
        counts[family].update(lamps=int(expected>0),faces=expected)
    faces = np.array(groups['wide']+groups['narrow'],'f4')
    return centre,faces,counts


def pack(part,reference):
    require(part.indices.max()<65536,'index exceeds viewer range')
    v = part.vertices
    xyz = np.ones((len(v),4),'f4')
    xyz[:,:3] = v['position']
    # M1GM already multiplied the bind shape into the palette. Retain the
    # original rest vertices and encode translations in the three W lanes.
    palette = np.empty((len(part.palette),3,4),'f4')
    palette[:,:,:3] = part.palette[:,:3,:3].transpose(0,2,1)
    palette[:,:,3] = part.palette[:,:3,3]
    # The packet normalized the weights. Repack the joint+fraction while
    # preserving the active influences, even for an exact unit weight.
    j = v['joints'].astype('f4')
    packed = np.clip(j+v['weights'],np.nextafter(j,j+1),np.nextafter(j+1,j))
    packed[v['weights']==0] = j[v['weights']==0]
    require(np.array_equal(np.floor(packed),j),'packed joint changed')
    check = v.copy()
    check['weights'] = packed-j
    require(np.array_equal(check['weights']>0,v['weights']>0),'lost joint influence')
    error = float(np.max(np.abs(skin(replace(part,vertices=check))-reference)))
    return (xyz,packed,part.indices.astype('u2'),palette),error


def native(lib,parts,xyz,tri,views):
    # Keep the buffers alive across the one native call. All preparation and
    # command validation are outside the timed loop.
    data = (Part*len(parts))()
    buffers = []
    counts = Counter()
    first = 0
    error = 0.
    for i,(part,offset,kind) in enumerate(parts):
        size = len(part.indices)
        require(np.array_equal(tri.ravel()[first:first+size],part.indices+offset),'part order')
        counts[kind] += size//3
        first += size
        if kind=='rigged':
            arrays,delta = pack(part,xyz[offset:offset+len(part.vertices)])
            buffers.append(arrays)
            error = max(error,delta)
            data[i] = Part(size,len(part.vertices),len(part.palette),*(a.ctypes.data for a in arrays))
        else:
            data[i] = Part(size,len(part.vertices),0)
    require(first==tri.size and all(counts[k] for k in ('rigged','rigid','body')),'missing geometry')
    n = len(views)
    cmd = np.empty((n*(len(parts)+tri.size//lib.blockSize()),5),'u4')
    samples = np.empty((1+rpt.WARM+rpt.RUNS,1+len(METER)),'u8')
    size = lib.replayRanges(data,C.sizeof(Part),len(parts),views.ctypes.data,n,len(samples),
                            samples.ctypes.data,cmd.ctypes.data,len(cmd))
    require(0<size<=len(cmd),'invalid or unstable native commands')
    require((samples[1:,1:]==samples[1,1:]).all(),'unstable warm range counters')
    cold,warm = [dict(zip(METER,map(int,row))) for row in samples[:2,1:]]
    for meter,builds in ((cold,len(buffers)),(warm,0)):
        require(meter['draws']==len(buffers)*n and meter['input']==counts['rigged']*n and
                meter['poses']==len(buffers) and meter['hits']==len(buffers)*(n-1) and
                meter['builds']==builds and meter['deferred']==meter['fallback']==0 and
                meter['spans']+(len(parts)-len(buffers))*n==size and
                meter['skipped']==len(tri)*n-int(cmd[:size,0].sum())//3,'native counter mismatch')
    cpu = dict(cold=[int(samples[0,0])],warm=samples[-rpt.RUNS:,0].tolist())
    return cmd[:size],cpu,dict(triangles_by_kind=dict(counts),rigged_parts=len(buffers),
                              max_repack_component_delta_m=error,cold=cold,warm=warm)


def partition(parts,v,tri,faces,kept,block):
    # Independently validate the selector on the original skinned vertices.
    # Each dropped block must fail one common lateral clip plane. Depth
    # rejection alone is insufficient because the viewer may clamp depth.
    limits = np.cumsum([0]+[len(p.indices) for p,_,_ in parts])
    dense = np.array([[b-a,1,a,0,i] for i in range(len(faces))
                      for a,b in zip(limits,limits[1:])],'u4')
    starts = np.concatenate([np.arange(a,b,block) for a,b in zip(limits,limits[1:])])
    owner = np.searchsorted(limits[1:],starts,side='right')
    rigged = np.array([kind=='rigged' for _,_,kind in parts])[owner]
    edges = np.append(starts,tri.size)
    require((kept[:,4]<len(faces)).all() and (kept[:,0]>0).all() and
            (kept[:,1]==1).all() and (kept[:,3]==0).all(),'bad draw format')
    dropped = []
    for i,face in enumerate(faces):
        cmd = kept[kept[:,4]==i].astype('i8')
        a = cmd[:,2]
        b = a+cmd[:,0]
        require(b[-1]<=tri.size and (b[:-1]<=a[1:]).all(),'invalid or overlapping draw')
        left,right = np.searchsorted(edges,[a,b])
        require((edges[left]==a).all() and (edges[right]==b).all() and
                (owner[left]==owner[right-1]).all(),'split block or crossed part boundary')
        delta = np.zeros(len(edges),int)
        delta[left] += 1
        delta[right] -= 1
        missing = np.cumsum(delta)[:-1]==0
        require(rigged[missing].all(),'classic body or rigid geometry rejected')
        x,y,z = face[1:,:3] @ (v-face[0,:3]).T
        code = ((x < -z).astype('u1') | ((x>z).astype('u1')<<1) |
                ((y < -z).astype('u1')<<2) | ((y>z).astype('u1')<<3))
        common = np.bitwise_and.reduceat(code[tri.ravel()],starts)
        require((common[missing]!=0).all(),'a dropped block intersects the face')
        dropped.extend([hi-lo,1,lo,0,i] for lo,hi in zip(np.r_[0,b],np.r_[a,tri.size]) if hi>lo)
    require(dropped,'no ranges culled')
    return dense,np.array(dropped,'u4')


def raster(gl,v,tri,dense,kept,dropped,prior,side=rpt.SIDE,measure=True):
    g = gl.g
    g._put(VERTICES,v)
    g._put(INDICES,tri)
    g._put(COMMANDS,np.concatenate((dense,kept,dropped)))
    g.use(gl.cast)
    work = dict(dense=[(0,len(dense))],kept=[(dense.nbytes,len(kept))],
                dropped=[(dense.nbytes+kept.nbytes,len(dropped))])
    depth = rpt.read(gl,work['dense'])
    expected = len(tri)*gl.n
    if prior is not None:
        require(np.any(depth) and sha(depth)==prior['depth_sha256'] and
                expected==prior['counters']['batch']['submitted'],'historical point reference changed')
    require(np.array_equal(depth,rpt.read(gl,work['kept'])),'changed depth with range selection')
    require(not rpt.read(gl,work['dropped']).any(),'discarded spans rasterized')
    stats = {k:rpt.pipeline_stats(gl,w) for k,w in work.items()}
    for k,cmd in zip(work,(dense,kept,dropped)):
        stats[k]['commands'] = len(cmd)
        require(stats[k]['submitted']*3==int(cmd[:,0].sum()),'GPU submission mismatch')
    require(stats['dense']['submitted']==expected==
            stats['kept']['submitted']+stats['dropped']['submitted'],'incomplete GPU partition')
    if side!=rpt.SIDE:
        require(not depth[:,side:,:].any() and not depth[:,:,side:].any(),'viewport overflow')
        depth = np.ascontiguousarray(depth[:,:side,:side])
    row = dict(depth_sha256=sha(depth),texels=depth.size,covered=int(np.count_nonzero(depth)),
               nonempty_faces=int(depth.any(axis=(1,2)).sum()),mismatch=0,discarded_coverage=0,counters=stats)
    del work['dropped']
    return row,rpt.times(gl,work) if measure else {}


def projector_raster(device,src,v,tri,faces,groups,commands,measure):
    # Use the same 544 array clear for timing. The viewport and depth counts
    # of unguarded narrow spots are exactly 512, with padding checked empty.
    viewport = device.ctx['fn']('glViewport',None,tr.I,tr.I,tr.I,tr.I)
    first = 0
    families,timing = {},{}
    counters = defaultdict(Counter)
    totals = Counter()
    for kind,counts in groups.items():
        last = first+counts['faces']
        if last==first:
            continue
        local = []
        for cmd in commands:
            subset = cmd[(cmd[:,4]>=first)&(cmd[:,4]<last)].copy()
            subset[:,4] -= first
            local.append(subset)
        side = rpt.vr.CORE if kind=='narrow' else rpt.SIDE
        viewport(0,0,side,side)
        gl = tr.Replay(device,src,faces[first:last],side=rpt.SIDE)
        row,results = raster(gl,v,tri,*local,None,side,measure)
        families[kind] = dict(row,**counts)
        for key in ('nonempty_faces','texels','covered','mismatch','discarded_coverage'):
            totals[key] += row[key]
        for k,item in row['counters'].items():
            counters[k].update(item)
        timing.update({kind+'_'+k:t for k,t in results.items()})
        first = last
    require(first==len(faces),'incomplete projector partition')
    return dict(totals,counters=dict(counters),families=families),timing


def run(folder,lib,projectors=False):
    src = tr.shaders()
    prior = json.loads(rpt.TARGET.read_bytes())
    hashes = {k:sha(s.encode()) for k,s in src.items()}
    require(hashes==prior['glsl_sha256'],'changed raster shaders')
    poses = {p['tick']:p for p in prior['poses']}
    rows,totals,cpu,gpu = [],Counter(),defaultdict(list),defaultdict(list)
    with Renderer(rpt.SIDE,rpt.SIDE) as device:
        for tick,key,bounds,_ in tr.st.assignments(folder):
            scene = rpt.vr.sample(folder/'packets'/f'{tick}.m1')
            p = poses[tick]
            if projectors:
                centre,faces,groups = projector_faces(scene,bounds)
                lamps = sum(c['lamps'] for c in groups.values())
            else:
                centre,faces,lamps = rpt.point_faces(scene,bounds)
                require(lamps==p['lamps'] and len(faces)==p['faces'],'changed point face census')
            parts = []
            def visit(part,offset,kind):
                if part.material.base[3]!=0:
                    parts.append((part,offset,kind))
            xyz,indices,nz,coverage,digest = tr.st.geometry(folder,tick,key,bounds,on_part=visit)
            require(digest==p['geometry_sha256'] and
                    coverage['complete_linked_geometry'] and not coverage['parts_outside_padded_body_bounds'],
                    'changed pose')
            v = np.ascontiguousarray(xyz-centre,'f4')
            tri = np.ascontiguousarray(indices[nz],'u4')
            require(len(tri)==p['triangles']==len(indices)-coverage['zero_base_alpha'],'alpha subset')
            views = matrices(centre,faces)
            kept,selection,meter = native(lib,parts,xyz,tri,views)
            dense,dropped = partition(parts,v,tri,faces,kept,lib.blockSize())
            if projectors:
                row,timing = projector_raster(device,src,v,tri,faces,groups,(dense,kept,dropped),True)
                # The captured frusta are symmetric. As a *separate* stress
                # control, shift both clip axes in the projection matrix.
                # Eye Z is -depth, so the existing shader represents the
                # same clip coordinates by subtracting each shift times front.
                shift = np.array((.25,-.125),'f4')
                views[:,1,2,:2] = shift
                shifted = faces.copy()
                shifted[:,1:3,:3] -= shift[:,None]*faces[:,3:4,:3]
                other,_,_ = native(lib,parts,xyz,tri,views)
                require(not np.array_equal(other,kept),'off-axis control did not change selection')
                all_cmd,lost = partition(parts,v,tri,shifted,other,lib.blockSize())
                row['off_axis'],_ = projector_raster(device,src,v,tri,shifted,groups,(all_cmd,other,lost),False)
                for kind,values in groups.items():
                    totals.update({kind+'_'+k:count for k,count in values.items()})
                for k in ('texels','covered','nonempty_faces','mismatch','discarded_coverage'):
                    totals['off_axis_'+k] += row['off_axis'][k]
                totals['off_axis_dropped'] += row['off_axis']['counters']['dropped']['submitted']
            else:
                gl = tr.Replay(device,src,faces,side=rpt.SIDE)
                row,timing = raster(gl,v,tri,dense,kept,dropped,p)
            row.update(tick=tick,geometry_sha256=digest,faces=len(faces),lamps=lamps,
                       triangles=len(tri),selector=meter,cold_ms=selection['cold'][0]/1e6,
                       warm_ms_p50_p95=tr.stats(selection['warm']).tolist(),
                       gpu_ms_p50_p95={k:tr.stats(t).tolist() for k,t in timing.items()})
            rows.append(row)
            totals.update({k:row[k] for k in ('triangles','texels','faces','lamps','covered','nonempty_faces',
                                              'mismatch','discarded_coverage')})
            for k,counts in row['counters'].items():
                totals.update({k+'_'+name:count for name,count in counts.items()})
            totals.update({'warm_'+k:count for k,count in meter['warm'].items()})
            for k,samples in selection.items():
                cpu[k].extend(samples)
            for k,samples in timing.items():
                gpu[k].extend(samples)
            print('tick',tick,'faces',len(faces),'culled',meter['warm']['skipped'],flush=True)
        require(len(rows)==len(poses)==6,'incomplete pose series')
        if projectors:
            require(totals['wide_side_faces'] and totals['narrow_oblique_faces'] and
                    totals['wide_oblique_faces'] and totals['off_axis_covered'],'missing projector controls')
            for kind in ('wide','narrow'):
                require(any(r['families'].get(kind,{}).get('covered') for r in rows),'empty '+kind+' replay')
            scope = ['Same six complete poses and pre-skinned vertices as triangle-repetition. Projectors only.',
                     'Cold nearby projector census, padded avatar versus each full tile. Wide uses 544 guarded, narrow 512 unguarded.',
                     'GPU timing by family includes a full 544 clear. Unused narrow padding checked clear and excluded from depth counts.',
                     'Synthetic off_axis repeats every view with projection entries P[0,2]=0.25, P[1,2]=-0.125. Excluded from captured totals and timing.']
        else:
            scope = ['Same six complete poses, guarded point views and pre-skinned vertices as triangle-repetition.']
        return dict(spdx='GPL-3.0-or-later',device=device.info['device'],gl=device.info['gl'],
                    glsl_sha256=hashes,**sources(),
                    side=rpt.SIDE,interior=rpt.vr.CORE,guard=rpt.vr.GUARD,block_indices=lib.blockSize(),
                    warmup=rpt.WARM,runs_per_pose=rpt.RUNS,summary=dict(totals),
                    native_ms_p50_p95={k:tr.stats(t).tolist() for k,t in cpu.items()},
                    gpu_ms_p50_p95={k:tr.stats(t).tolist() for k,t in gpu.items()},
                    scope=[*scope,
                           'All nonzero base alpha triangles opaque, both windings. Classic body and rigid parts pass unchanged.',
                           'M1GM folds bind shape into palettes. Joint fractions are repacked from normalized weights. No live VBO capture.',
                           'g++ -O3 native selection includes begin, faces and span emission for one pose. Each iteration reposes bounds.',
                           'Cold is one empty cache per pose. Warm excludes cold and warmup. No input packing or GL calls in CPU time.',
                           'GPU elapsed includes array clear and one indirect batch, dense per part versus kept spans. Dropped spans checked separately.',
                           'Excludes uploads, textures, transmission, skinning, live copies, scene, receivers and other avatars. No FPS estimate.'],
                    poses=rows)


if __name__=='__main__':
    import _ctypes
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    parser.add_argument('--projectors',action='store_true',help='check wide and narrow projectors plus off-axis controls')
    args = parser.parse_args()
    root = tr.REPO/'.fixture-tmp/m01'
    root.mkdir(exist_ok=True,parents=True)
    os.environ['TEMP'] = os.environ['TMP'] = str(root)
    with tempfile.TemporaryDirectory(dir=root) as work:
        inputs = sources()
        bridge = build(Path(work))
        try:
            result = run(args.folder,bridge,args.projectors)
            require(all(result[k]==v for k,v in inputs.items()),'replay sources changed during test')
        finally:
            _ctypes.FreeLibrary(bridge._handle)
    if args.record:
        target = PROJECTORS if args.projectors else TARGET
        target.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(result['summary'])
    print(result['native_ms_p50_p95'],result['gpu_ms_p50_p95'])
