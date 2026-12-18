# SPDX-License-Identifier: GPL-3.0-or-later
"""Render local M1GM snapshots offline. No viewer or network access."""
import argparse
from dataclasses import replace
from hashlib import sha256
import json
from pathlib import Path
import time

import numpy as np
from PIL import Image

from room import Revisions, load, require
from room_gpu import Renderer


def viewpoint(camera,offset=(0.,0.,0.),yaw=0.,pitch=0.,pivot=0.):
    """Metres forward, left, up in initial camera space. Positive yaw looks left."""
    require(camera is not None,'missing world camera')
    require(np.isfinite([*offset,yaw,pitch,pivot]).all() and pivot>=0,'camera arguments')
    a,b = np.radians([yaw,pitch])
    forward = np.cos(a)*camera.at + np.sin(a)*camera.left
    left = np.cos(a)*camera.left - np.sin(a)*camera.at
    at = np.cos(b)*forward + np.sin(b)*camera.up
    up = np.cos(b)*camera.up - np.sin(b)*forward
    origin = camera.eye + offset[0]*camera.at + offset[1]*camera.left + offset[2]*camera.up
    return replace(camera,eye=origin+pivot*(camera.at-at),at=at,left=left,up=up)


def packets(folder):
    folder = Path(folder)
    if (folder/'packets').is_dir():
        folder = folder/'packets'
    paths = sorted(folder.glob('*.m1'),key=lambda p:int(p.stem))
    require(paths and not list(folder.glob('*.partial')),'missing or incomplete packets')
    require({p.stem for p in paths}=={p.stem for p in folder.glob('*.m1g')},
            'geometry companions are missing or orphaned')
    return paths


def replay(folder,output,*,width=1280,height=800,sample=None,views=(0.,),pitch=0.,pivot=0.,
           offset=(0.,0.,0.),lights=True):
    paths = packets(folder)
    require(1<=width<=8192 and 1<=height<=8192 and width*height<=16777216,'invalid viewport')
    output = Path(output)
    output.mkdir(exist_ok=True,parents=True)
    records, rendered = [],0
    staged = None
    revisions = Revisions()
    with Renderer(width,height) as gpu:
        for path in paths:
            if sample and int(path.stem)!=sample:
                continue
            start = time.perf_counter()
            frame = load(path)
            require(frame.scene.tick==int(path.stem),'sample identity mismatch')
            if not frame.scene.world:
                continue
            rec = frame.summary()
            rec['census_sha256'] = frame.scene.digest
            rec['revisions'],_ = revisions.advance(frame)
            rec['decode_ms'] = round((time.perf_counter()-start)*1000,3)
            records.append(rec)
            if frame.camera is None or not rec['parts']:
                rec['skipped'] = 'no main camera or no captured surfaces'
                continue
            layout = tuple((frame.scene.items[k].key,m.geometry,m.material)
                           for k,m in frame.meshes.items() if m.parts)
            rec['pose_only'] = layout==staged
            if rec['pose_only']:
                rec['stage_ms'] = gpu.repose([p.palette for p in frame.parts],
                                             [p.center for p in frame.parts])
            else:
                rec['stage_ms'] = gpu.prepare(frame.parts,share=True)
                staged = layout
            rec['views'] = []
            for i,yaw in enumerate(views):
                camera = viewpoint(frame.camera,offset,yaw,pitch,pivot)
                rgba,depth,stats = gpu.replay(camera,frame.lights if lights else [])
                require(np.isfinite(depth).all() and depth.min()>=0 and depth.max()<=1,'depth range')
                name = f'{path.stem}-{i:03}.png'
                Image.fromarray(rgba).save(output/name)
                rec['views'].append(dict(file=name,yaw=yaw,depth_sha256=sha256(depth).hexdigest(),
                                         rgba_sha256=sha256(rgba).hexdigest(),**stats))
                rendered += 1
            print('Frame',frame.scene.tick,rec['triangles'],'triangles,',rec['resolved'],'of',
                  rec['controllers'],'control avatars resolved,',rec['unknown_casters'],'unknown bounds',
                  flush=True)
            del frame
        result = dict(device=gpu.info,size=[width,height],offset=offset,pitch=pitch,pivot=pivot,
                      lights=lights,frames=records,rendered=rendered)
    require(rendered>0,'no renderable world snapshots')
    pending = output/'replay.json.partial'
    pending.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8')
    pending.replace(output/'replay.json')
    return result


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('output',type=Path)
    parser.add_argument('--width',type=int,default=1280)
    parser.add_argument('--height',type=int,default=800)
    parser.add_argument('--sample',type=int)
    parser.add_argument('--yaw',dest='views',type=float,nargs='+',default=[0.])
    parser.add_argument('--pitch',type=float,default=0.)
    parser.add_argument('--pivot',type=float,default=0.)
    parser.add_argument('--offset',nargs=3,type=float,default=(0.,0.,0.))
    parser.add_argument('--no-points',dest='lights',action='store_false')
    replay(**vars(parser.parse_args()))
