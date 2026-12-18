# SPDX-License-Identifier: GPL-3.0-or-later
"""Fixed 60-body workload. No network, viewer, saved scenes or presentation."""
import argparse
from dataclasses import replace
from hashlib import sha256
import json
from pathlib import Path
import time

import numpy as np
from PIL import Image

import body_assets
from room import Camera, Light, require
from room_gpu import Renderer

OUTPUT = Path(__file__).resolve().parents[1]/'evidence/room-bench.json'
LOCAL = OUTPUT.parents[3]/'.fixture-tmp/m01/room-proof'


def series():
    # The same mesh streams under 60 independently phased skeletons.
    # Cache only the 12 elbow poses. Camera and root translations vary.
    templates = [body_assets.parts(elbow=.90*np.sin(i*np.pi/6)) for i in range(12)]
    root = np.array([[-(i//10)*1.8,(i%10-4.5)*1.92,3576.] for i in range(60)])
    base = np.stack([[p.center for p in parts] for parts in templates])
    groups = [np.stack([pose[i].palette for pose in templates]) for i in range(8)]
    def pose(t):
        phase = (np.arange(60)*5+t)%12
        xyz = root.copy()
        xyz[0,0] += .35*np.sin(t*np.pi/12)
        matrices = []
        for g in groups:
            m = g[phase].copy()
            m[:,:,:3,3] += xyz[:,None,:]
            matrices.append(m)
        centres = (base[phase]+xyz[:,None,:]).reshape(-1,3)
        palettes = [m[i] for i in range(60) for m in matrices]
        return palettes,centres

    pal,centres=pose(0)
    parts = [replace(p,palette=pal[i],center=centres[i],key=(i//8+1,1))
             for i,p in enumerate(templates[0]*60)]
    lights = [Light(pt+np.array([.65,0,2.1]),(.85,.56,.27) if i%2 else (.21,.45,.82),3.25)
              for i,pt in enumerate(root)]
    lights += [Light(np.array([1.5,i*3.-7.5,3578.2]),(1.,.75,.48),5.) for i in range(6)]
    return parts,lights,pose


def camera(t):
    angle = -.22
    c,s = np.cos(angle),np.sin(angle)
    return Camera(np.array([10.+.5*np.cos(t*np.pi/12),.37*np.sin(t*np.pi/12),3580.]),
                  np.array([-c,0,s]),np.array([0.,-1.,0.]),np.array([s,0,c]),.92,.05,60.)


def pct(a):
    return np.percentile(a,[50,95],axis=0).round(5).tolist()


def trial():
    LOCAL.mkdir(parents=True,exist_ok=True)
    parts,lights,pose = series()
    with Renderer(1280,800) as gpu:
        start = time.perf_counter()
        gpu.prepare(parts)
        first,z,stats = gpu.replay(camera(0),lights)
        first_ms = (time.perf_counter()-start)*1000
        Image.fromarray(first).save(LOCAL/'crowd.png')
        require(stats['triangles']==60*9090 and stats['lights']==66,'wrong measured workload')
        require(np.count_nonzero(z)>15000,'missing visible geometry')
        measures = {}
        for label in ('camera','animated'):
            timings = []
            for t in range(56):
                start = time.perf_counter()
                if label=='animated':
                    palettes,centres = pose(t)
                    gpu.repose(palettes,centres)
                rgba,depth,s = gpu.replay(camera(t),lights)
                elapsed = (time.perf_counter()-start)*1000
                if label=='animated':
                    require(s['vertex_bytes_written']==s['index_bytes_written']==0,'re-upload')
                if t>=8:
                    timings.append([s['gpu_ms'],elapsed])
                if t==5:
                    if label=='camera':
                        stationary=rgba
                    else:
                        changed = int(np.count_nonzero(np.any(stationary!=rgba,axis=2)))
                        require(changed>500,'pose not visible')
                        Image.fromarray(rgba).save(LOCAL/'animated.png')
                        # Compare at the exact same camera with a full scene
                        # submission using independently replaced poses.
                        fresh = [replace(p,palette=mat,center=centre)
                                 for p,mat,centre in zip(parts,palettes,centres)]
                        ref,refz,_ = gpu.render(fresh,camera(t),lights)
                        require(np.array_equal(ref,rgba) and np.array_equal(refz,depth),'pose-only drift')
            times = np.asarray(timings)
            measures[label] = dict(gpu_ms=pct(times[:,0]),wall_ms=pct(times[:,1]),
                                   over_40ms=int(np.count_nonzero(times[:,1]>40)))
        gpu.repose(*pose(0))
        back,zback,_ = gpu.replay(camera(0),lights)
        require(np.array_equal(back,first) and np.array_equal(z,zback),'return-to-rest drift')
        return dict(spdx='GPL-3.0-or-later',device=gpu.info,draw_calls=stats['draw_calls'],
                    scope='Synthetic local base meshes with 60 phased elbow poses, 66 point lights at 1280x800. No world, texture streaming, shadow maps, skin solving or presentation.',
                    timing='Median and p95 of 48 frames after 8 warmups. GPU includes tiled lighting and raster. Wall includes Python, pose selection, GL, synchronization and full RGBA and depth readback. Startup and first submission excluded.',
                    initial_wall_ms=round(first_ms,5),vertices=stats['vertices'],triangles=stats['triangles'],
                    initial_geometry_bytes=stats['vertex_bytes_written']+stats['index_bytes_written'],
                    changed_pixels=changed,rgba_sha256=sha256(first).hexdigest(),measurements=measures)


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    result = trial()
    print('PASS',result['measurements'])
    if args.record:
        OUTPUT.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
