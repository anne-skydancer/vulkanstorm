# SPDX-License-Identifier: GPL-3.0-or-later
"""Paired GL admission replay for skinned shadow faces, using private M1 geometry."""
import _ctypes
import argparse
from collections import Counter, defaultdict
import ctypes as C
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile

import reuse_skin as rs
import caster_reach as reach
import numpy as np
from replay import require,sha
from room_gpu import Renderer, INDICES, COMMANDS

rr,tr,rpt = rs.rr,rs.tr,rs.rpt
vr = rpt.vr
TARGET = rr.TARGET.with_name('shadow-demand.json')
HEADER = rr.HEADER.with_name('llshadowdemand.h')
MODES = ('face','radius','demand')
KINDS = ('point','wide','narrow')


def bridge(tmp):
    # Extend the proof-only view record after its two matrices. Native
    # viewer inputs and original rigged draw/emit loop are unchanged.
    code = rr.BRIDGE.read_text(encoding='utf-8')
    for a,b in [('#include "llshadowranges.h"','#include "llshadowdemand.h"'),
                ('matrices+layer*32','matrices+layer*56'),
                ('const Face face(view,view+16);','''llshadowdemand::Face face(view,view+16);
                auto vec=[view](unsigned i){ return Vec{view[i],view[i+1],view[i+2]}; };
                if (!view[53]) {
                    face.configure(vec(32),vec(35),view[38],view[39],view[40]);
                    if (view[52] && !view[54]) face.beam(vec(41),vec(44),vec(47),view[50],view[51]);
                }''')]:
        require(code.count(a)==1,'bridge layout changed')
        code = code.replace(a,b)
    path,dll = tmp/'demand.cpp',tmp/'demand.dll'
    path.write_text(code,encoding='utf-8',newline='\n')
    subprocess.run(['g++.exe','-std=c++20','-O3','-Wall','-Wextra','-Werror','-shared','-static',
                    '-I',HEADER.parent,path,'-o',dll],cwd=tmp,check=True)
    lib = C.CDLL(str(dll))
    lib.replayRanges.argtypes = [C.POINTER(rr.Part),rr.U,rr.U,rr.P,rr.U,rr.U,rr.P,rr.P,rr.U]
    lib.replayRanges.restype = lib.blockSize.restype = rr.U
    return lib,sha(code.encode())


def census(scene,bounds):
    centre,points,count = rpt.point_faces(scene,bounds)
    other,projectors,groups = rr.projector_faces(scene,bounds)
    require(np.array_equal(centre,other),'inconsistent origin')
    groups['point'] = dict(lamps=count,faces=len(points))
    faces = np.vstack((points,projectors))
    info = {k:[] for k in KINDS}
    accepted = vr.point_sets(scene.lamps,scene.eye,set(),set())[1]
    lo,hi = np.array(bounds).reshape(2,3)
    half = .5*(hi-lo)+vr.PAD
    for lamp in scene.lamps:
        if lamp.spot:
            if not lamp.nearby or math.dist(lamp.position,scene.eye)-lamp.radius>vr.REACH:
                continue
        elif lamp.key not in accepted:
            continue
        kind,origin,apex,d,beam,basis = reach.geometry(lamp)
        radius = 1.5*lamp.radius
        far = radius+d
        tangent = max(beam[3:5]) if kind=='narrow' else 1.
        params = np.zeros(24)
        params[:9] = (*lamp.position,*origin,radius,far,tangent)
        if kind=='wide':
            forward,right,up,tx,ty,_ = beam
            params[9:21] = (*forward,*right,*up,tx,ty,1.)
        hits = vr.poses(lamp,[(centre,half)])['guarded_'+kind]
        if not hits:
            continue
        # Current static projection guards in LLProjectorShadows::drawAvatars.
        # Record these separately from the all-enabled geometric controls.
        params[21] = int(kind!='point' and d<.01)
        params[22] = int(kind=='wide' and radius<=lamp.spot[1][2]+.01)
        require(apex>=0 and radius>0 and tangent>0 and np.isfinite(params).all(),'invalid lamp')
        # A face's position, axial basis and tangent must agree with the
        # physical light attached here, including when two centres coincide.
        offset = centre-np.asarray(origin)
        ids = []
        for f,r,u in basis:
            volume = beam if kind=='narrow' else (f,r,u,rpt.SIDE/vr.CORE,rpt.SIDE/vr.CORE,max(.05,d+.01))
            if vr.overlaps(offset,half,*volume,far):
                ids.append((f,r,u))
        require(len(ids)==hits,'lamp metadata admission')
        info[kind].extend((params,b) for b in ids)
    metadata = []
    for kind in KINDS:
        require(groups[kind]['faces']==len(info[kind]),'lost '+kind+' face')
        for params,(front,right,up) in info[kind]:
            face = faces[len(metadata)]
            require(np.allclose(face[0,:3],params[3:6]-centre,atol=2e-6) and
                    face[3,3]==np.float32(params[7]) and np.allclose(face[3,:3],front,atol=1e-6) and
                    np.allclose(np.abs(face[1:3,:3]/np.linalg.norm(face[1:3,:3],axis=1)[:,None]),
                                np.abs([right,up]),atol=1e-6),'lamp or axis mismatch')
            metadata.append(params)
    require(len(metadata)==len(faces),'incomplete face metadata')
    return rr.matrices(centre,faces),faces,np.stack(metadata),groups


def partition(parts,tri,commands,n,block):
    # Every command must be a whole sequence of blocks from one part. Verify
    # that the new streams only remove rigged blocks retained by the old one.
    ends = np.cumsum([0]+[len(p.indices) for p,_,_ in parts])
    starts = np.concatenate([np.arange(a,b,block) for a,b in zip(ends,ends[1:])])
    edges = np.append(starts,tri.size)
    owner = np.searchsorted(ends[1:],starts,side='right')
    rigid = np.array([kind!='rigged' for _,_,kind in parts])[owner]
    def mask(cmd):
        require((cmd[:,4]<n).all() and (cmd[:,0]>0).all() and
                (cmd[:,1]==1).all() and (cmd[:,3]==0).all(),'invalid indirect format')
        out = []
        for i in range(n):
            rows = cmd[cmd[:,4]==i].astype('i8')
            a,b = rows[:,2],rows[:,2]+rows[:,0]
            require(len(a) and b[-1]<=tri.size and (b[:-1]<=a[1:]).all(),'overlap or end violation')
            l,r = np.searchsorted(edges,[a,b])
            require((edges[l]==a).all() and (edges[r]==b).all() and
                    (owner[l]==owner[r-1]).all(),'command split or outside part')
            delta = np.zeros(len(edges),int)
            delta[l]+=1
            delta[r]-=1
            out.append(np.cumsum(delta)[:-1]!=0)
            require(out[-1][rigid].all(),'rigid or classic body rejected')
        return np.array(out)
    face,radius,demand = [mask(commands[k]) for k in MODES]
    require(not (demand&~radius).any() and not (radius&~face).any(),'non-monotone selection')
    omitted = []
    for i,removed in enumerate(face&~demand):
        transitions = np.diff(np.pad(removed.astype('i1'),1))
        for l,r in zip(np.flatnonzero(transitions==1),np.flatnonzero(transitions==-1)):
            omitted.append([edges[r]-edges[l],1,edges[l],0,i])
    dropped = np.array(omitted,'u4').reshape(-1,5)
    require(commands['face'][:,0].sum()==commands['demand'][:,0].sum()+dropped[:,0].sum(),
            'incomplete removed stream')
    return dropped


def distances(position,params):
    # Test the original ray hit against the expanded solid-angle and
    # distance bounds in double precision, without using native predicates.
    lamp,origin = params[:3],params[3:6]
    radius,far,tangent = params[6:9]
    pitch = 2*far*tangent/vr.CORE
    margin = .025+min(12*pitch,max(.045,1.4*pitch))+2*math.sqrt(2)*pitch
    limit = max(np.linalg.norm(origin-lamp),radius+margin)
    require(abs(limit-reach.support(radius,np.linalg.norm(origin-lamp),far,tangent,vr.CORE))<1e-8,
            'receiver envelope drift')
    sphere = np.linalg.norm(position-lamp,axis=1)-limit
    beam = np.full(len(position),-np.inf)
    if params[20]:
        f,r,u = params[9:18].reshape(3,3)
        tx,ty = params[18:20]
        direction = position-origin
        for axis,t in [(r,tx),(u,ty)]:
            for sign in (-1,1):
                normal = sign*axis-t*f
                beam = np.maximum(beam,direction@normal/np.linalg.norm(normal)-margin)
    return sphere,beam


def audit(old,new,mode,views,params,side):
    count = Counter(changed=0,range_only=0,beam_only=0,both=0,reachable=0)
    minimum = math.inf
    for a,b,view,p in zip(old,new,views,params,strict=True):
        y,x = np.nonzero(a!=b)
        if not len(y):
            continue
        # The fixture reverses only the window depth range. Invert the
        # uploaded projection and modelview at every actual changed texel.
        require((a[y,x]>b[y,x]).all() and x.max()<side and y.max()<side,'gain or viewport overflow')
        clip = np.column_stack(((x+.5)*2/side-1,(y+.5)*2/side-1,
                                1-2*a.view('f4')[y,x].astype(float),np.ones(len(x))))
        world = clip@np.linalg.inv(view[0].astype(float)@view[1].astype(float))
        require((world[:,3]>0).all() and np.isfinite(world).all(),'invalid unprojection')
        pos = world[:,:3]/world[:,3:]
        sphere,beam = distances(pos,p)
        if mode=='radius' or (mode=='gated' and p[22]):
            beam.fill(-np.inf)
        outside = np.maximum(sphere,beam)
        minimum = min(minimum,float(outside.min()))
        count.update(changed=len(x),range_only=int(((sphere>0)&(beam<=0)).sum()),
                     beam_only=int(((sphere<=0)&(beam>0)).sum()),both=int(((sphere>0)&(beam>0)).sum()),
                     reachable=int((outside<=0).sum()))
    require(count['changed']==sum(count[k] for k in ('range_only','beam_only','both','reachable')),
            'demand classification mismatch')
    require(not count['reachable'],f'{mode} changed a reachable hit: {count}, min={minimum}')
    return dict(count),round(minimum,6) if math.isfinite(minimum) else None



def replay(device,src,parts,xyz,tri,kind,faces,views,params,cmd,prior):
    side = vr.CORE if kind=='narrow' else rpt.SIDE
    fn = device.ctx['fn']
    fn('glViewport',None,tr.I,tr.I,tr.I,tr.I)(0,0,side,side)
    gl = tr.Replay(device,src,faces,side=rpt.SIDE)
    rs.upload(device,parts,xyz,views)
    device._put(INDICES,tri)
    device._put(COMMANDS,np.concatenate(list(cmd.values())))
    device.use(gl.cast)
    work,offset = {},0
    for name,c in cmd.items():
        work[name] = [(offset,len(c))] if len(c) else []
        offset += c.nbytes
    stats = {}
    pixels = {}
    for name,w in work.items():
        depth = rpt.read(gl,w)
        require(not depth[:,side:,:].any() and not depth[:,:,side:].any(),'narrow padding')
        pixels[name] = depth[:,:side,:side]
        stats[name] = rpt.pipeline_stats(gl,w)
        require(stats[name]['submitted']*3==cmd[name][:,0].sum(),'pipeline statistics')
        stats[name]['commands'] = len(cmd[name])
    baseline = pixels['face']
    require(stats['face']['submitted']==prior['counters']['kept']['submitted'],'reference draw count')
    if kind=='point':
        require(sha(baseline)==prior['depth_sha256'],'point depth reference drift')
    require(np.array_equal(np.maximum(pixels['demand'],pixels['omitted']),baseline),
            'partition altered the full shadow map')
    expected = np.where(params[:,21,None,None]>0,baseline,
                        np.where(params[:,22,None,None]>0,pixels['radius'],pixels['demand']))
    require(np.array_equal(expected,pixels['gated']),'gated face mismatch')
    checks = {}
    for name in ('radius','demand','omitted','gated'):
        old,new = ((pixels[name],np.zeros_like(baseline)) if name=='omitted'
                   else (baseline,pixels[name]))
        checks[name],gap = audit(old,new,name,views,params,side)
        checks[name]['min_separation_m'] = gap
    # A strict sphere-only control isolates additional changes made by beam rejection.
    checks['beam'],gap = audit(pixels['radius'],pixels['demand'],'demand',views,params,side)
    checks['beam']['min_separation_m'] = gap
    if kind!='wide':
        require(np.array_equal(cmd['demand'],cmd['radius']),'beam applied to nonwide lamp')
    del work['omitted']
    timings = rpt.times(gl,{k:work[k] for k in ('face','radius','gated','demand')})
    hashes = {k:sha(np.ascontiguousarray(d)) for k,d in pixels.items()}
    row = dict(texels=baseline.size,covered=int(np.count_nonzero(baseline)),counters=stats,
               short_apex_faces=int(params[:,21].sum()),inverted_cone_faces=int(params[:,22].sum()),
               checks=checks,depth_sha256=hashes)
    fn('glDeleteFramebuffers',None,tr.I,tr.P)(1,C.byref(gl.fb))
    fn('glDeleteTextures',None,tr.I,tr.P)(1,C.byref(gl.tex))
    for p in (gl.cast,gl.inspect):
        fn('glDeleteProgram',None,tr.U)(p)
    device._check('demand raster')
    return row,timings


def paired(data):
    per = {k:tr.stats(t).tolist() for k,t in data.items()}
    delta = np.asarray(data['face'])-np.asarray(data['demand'])
    gated = np.asarray(data['face'])-np.asarray(data['gated'])
    return dict(gpu_ms_p50_p95=per,pairs=len(delta),demand_faster=int(np.sum(delta>0)),
                gated_faster=int(np.sum(gated>0)),paired_face_minus_gated_ms_p50_p95=tr.stats(gated).tolist(),
                paired_face_minus_demand_ms_p50_p95=tr.stats(delta).tolist())


def summarize(rows,kind):
    counter = Counter()
    gaps = {k:[] for k in ('demand','gated')}
    for pose in rows:
        for name,row in pose['families'].items():
            if kind!='all' and kind!=name:
                continue
            counter.update({k:row[k] for k in ('faces','lamps','texels','covered','short_apex_faces','inverted_cone_faces')})
            for mode in (*MODES,'gated'):
                counter.update({mode+'_'+k:v for k,v in row['counters'][mode].items()})
            for mode,stats in row['checks'].items():
                counter.update({mode+'_'+k:v for k,v in stats.items() if k!='min_separation_m'})
            for mode in gaps:
                gap = row['checks'][mode]['min_separation_m']
                if gap is not None:
                    gaps[mode].append(gap)
    require(counter['faces']>0 and counter['face_submitted']>=counter['radius_submitted']>=
            counter['demand_submitted']>0,'non-monotone triangle totals')
    return dict(counter,removed_percent=round(100*(1-counter['demand_submitted']/counter['face_submitted']),4),
                gated_removed_percent=round(100*(1-counter['gated_submitted']/counter['face_submitted']),4),
                min_separation_m=min(gaps['demand'],default=None),
                gated_min_separation_m=min(gaps['gated'],default=None))


def inputs():
    return dict(ranges=sha(rr.HEADER.read_bytes()),demand=sha(HEADER.read_bytes()),
                skin=sha(rs.TARGET.read_bytes()),projectors=sha(rr.PROJECTORS.read_bytes()),
                replay=sha(Path(__file__).read_bytes()),reference_bridge=sha(rr.BRIDGE.read_bytes()))


def run(folder,old,new):
    reach.controls()
    programs,pins = rs.programs()
    point = json.loads(rs.TARGET.read_bytes())
    proj = json.loads(rr.PROJECTORS.read_bytes())
    require(point['shader_functions']==pins and sha(programs['cast'].encode())==point['fixture_shader_sha256']
            and old.blockSize()==new.blockSize()==proj['block_indices'],'different fixture')
    poses = []
    elapsed = {k:defaultdict(list) for k in KINDS}
    cpu = defaultdict(list)
    with Renderer(rpt.SIDE,rpt.SIDE) as device:
        for tick,key,bounds,_ in tr.st.assignments(folder):
            scene = vr.sample(folder/'packets'/f'{tick}.m1')
            views,faces,params,groups = census(scene,bounds)
            parts = []
            def collect(p,offset,kind):
                if p.material.base[3]!=0:
                    parts.append((p,offset,kind))
            xyz,indices,nz,coverage,digest = tr.st.geometry(folder,tick,key,bounds,on_part=collect)
            p = next(row for row in point['poses'] if row['tick']==tick)
            q = next(row for row in proj['poses'] if row['tick']==tick)
            require(digest==p['geometry_sha256']==q['geometry_sha256'] and
                    coverage['complete_linked_geometry'] and not coverage['parts_outside_padded_body_bounds'],
                    'incomplete pose')
            tri = np.ascontiguousarray(indices[nz],'u4')
            combined = np.column_stack((views.reshape(len(views),32),params)).astype('f4')
            require(combined.shape==(len(views),56) and combined.flags.c_contiguous,'native layout')
            gated = combined.copy()
            combined[:,53:55] = 0
            radius = combined.copy()
            radius[:,52] = 0
            commands = {}
            for mode,lib,records in zip(MODES,(old,new,new),(views,radius,combined)):
                commands[mode],times,_ = rr.native(lib,parts,xyz,tri,records)
                cpu[mode].extend(times['warm'])
            commands['omitted'] = partition(parts,tri,commands,len(faces),old.blockSize())
            # The live wrapper falls back per face before calling configure()
            # or beam(). Replay those exact command streams in face order.
            modes = np.where(params[:,21]>0,'face',np.where(params[:,22]>0,'radius','demand'))
            expected = np.concatenate([commands[k][commands[k][:,4]==i] for i,k in enumerate(modes)])
            commands['gated'],times,_ = rr.native(new,parts,xyz,tri,gated)
            cpu['gated'].extend(times['warm'])
            require(np.array_equal(expected,commands['gated']),'native fallback selection disagrees')
            families = {}
            start = 0
            for name in KINDS:
                counts = groups[name]
                end = start+counts['faces']
                prior = p if name=='point' else q['families'][name]
                require(prior['faces']==end-start and prior['lamps']==counts['lamps'],'different census')
                subset = {}
                for mode,c in commands.items():
                    local = c[(c[:,4]>=start)&(c[:,4]<end)].copy()
                    local[:,4] -= start
                    subset[mode] = local
                s = slice(start,end)
                row,timing = replay(device,programs,parts,xyz,tri,name,faces[s],views[s],params[s],subset,prior)
                families[name] = dict(row,**counts,**paired(timing))
                for k,v in timing.items():
                    elapsed[name][k].extend(v)
                start = end
                print(tick,name,[row['counters'][m]['submitted'] for m in MODES],
                      row['checks']['demand'],flush=True)
            require(start==len(faces),'incomplete family partition')
            poses.append(dict(tick=tick,geometry_sha256=digest,triangles=len(tri),families=families))
        summary = {k:summarize(poses,k) for k in (*KINDS,'all')}
        require(len(poses)==6 and summary['point']['faces']==point['summary']['faces'] and
                summary['wide']['faces']+summary['narrow']['faces']==proj['summary']['faces'] and
                summary['all']['face_submitted']>summary['all']['radius_submitted']>
                summary['all']['demand_submitted'],'missing demand controls')
        return dict(spdx='GPL-3.0-or-later',gl=device.info['gl'],device=device.info['device'],
                    shader_functions=pins,interior=vr.CORE,guard=vr.GUARD,block_indices=old.blockSize(),
                    warmup=rpt.WARM,runs_per_pose=rpt.RUNS,summary=summary,
                    per_family={k:paired(v) for k,v in elapsed.items()},
                    warm_native_ms_p50_p95={k:tr.stats(v).tolist() for k,v in cpu.items()},
                    scope=[
                        'Six complete earlier poses of one avatar with the same guarded point, wide and 512 unguarded narrow assignments. '
                        'Opaque two-sided nonzero base alpha. Original skin shader bodies with repacked rigged inputs. Rigid and classic body unchanged.',
                        'Face is the original lateral test. Radius adds the physical-lamp envelope. Demand adds the wide projector beam. '
                        'Each skipped span was drawn separately. Per texel, max of retained and removed reversed D32F equals face-only.',
                        'Gated uses the captured projector distances and prim sizes. At d < 1 cm use face-only. '
                        'At radius <= prim Z size + 1 cm disable the beam. Assume all tiles are current and ready. '
                        'Live age, pose compatibility, admission, and other fallback decisions are outside this replay.',
                        'Unproject each displaced nearest depth at its actual texel centre using the uploaded matrices. '
                        'Check expanded radial and beam support independently in double precision, including a 25 mm shift, '
                        'search and PCF footprint, bilinear and spare texel, with the virtual apex included. '
                        'Minimum separation is beyond this support before native floating-point slack.',
                        'Only valid for matching current projection and physical light, positive depth, axial clip and 512 interiors. '
                        'No scene, alpha textures, tint, stale maps, differing poses, depth clamp or polygon offset. '
                        'Does not prove live equivalence or general floating-point safety.',
                        'GPU query pairs rotate variant order, one clear and one layered indirect batch per family. '
                        'Narrow clears the same 544 array with padding checked empty. CPU times cover native selection and emission of all views. '
                        'No upload, sorting, command joining, viewer submission, receiver work or FPS extrapolation.'],poses=poses)


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    root = tr.REPO/'.fixture-tmp/m01'
    root.mkdir(exist_ok=True,parents=True)
    os.environ['TEMP'] = os.environ['TMP'] = str(root)
    source = inputs()
    with tempfile.TemporaryDirectory(dir=root) as tmp:
        old = rr.build(Path(tmp))
        try:
            new,bridge_sha = bridge(Path(tmp))
            try:
                result = run(args.folder,old,new)
            finally:
                _ctypes.FreeLibrary(new._handle)
        finally:
            _ctypes.FreeLibrary(old._handle)
    require(inputs()==source,'changed source during replay')
    result['sources'] = dict(source,generated_bridge=bridge_sha)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(result['summary']['all'])
    print(result['per_family'])
