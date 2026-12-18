# SPDX-License-Identifier: GPL-3.0-or-later
"""Native packet writer -> independent double-precision checks -> offscreen GL replay."""
import argparse
from dataclasses import replace
from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib

import numpy as np
from PIL import Image

import body_assets
import room_controls
from room import Camera, Light, Revisions, load, skin, unpack, require
from room_gpu import Renderer
from room_replay import viewpoint

ROOT = Path(__file__).resolve().parents[3]
TMP = ROOT/'.fixture-tmp/m01'
PROOF = TMP/'room-proof'
EVIDENCE = Path(__file__).resolve().parents[1]/'evidence/room.json'


def reject(census,payload):
    try:
        unpack(census,payload)
    except ValueError:
        return
    raise AssertionError('malformed scene accepted')


def fixture():
    PROOF.mkdir(parents=True,exist_ok=True)
    reference = None
    for jobs in (1,2,4,8):
        with tempfile.TemporaryDirectory(dir=TMP) as out:
            subprocess.run([TMP/'room_fixture.exe',str(jobs)],cwd=out,check=True)
            samples = [((Path(out)/f'{n}.m1').read_bytes(),(Path(out)/f'{n}.m1g').read_bytes())
                       for n in range(1,10)]
            if reference is not None:
                require(reference==samples,'nondeterministic packet')
            reference = samples
    for tick,(census,payload) in enumerate(samples,1):
        (PROOF/f'{tick}.m1').write_bytes(census)
        (PROOF/f'{tick}.m1g').write_bytes(payload)
    census,payload = samples[0]
    for bad in [payload[:7],payload[:-1],payload+b'x',payload[:64]+b'Q'+payload[65:],
                payload[:-1]+bytes([payload[-1]^1])]:
        reject(census,bad)
    reject(samples[1][0],payload)
    # First object in the v2 fixture. Recompute the checksum to exercise
    # semantic validation, including a non-conservative bound.
    prefix = 28+4+64*64*4+4
    length, = struct.unpack_from('<I',payload,prefix)
    for offset,value in [(0,33),(24,0x42c80000),(56+4,0xffffffff),
                         (72,0x80000000),(72+32,77),(72+48,0),(72+24*64,999)]:
        data = bytearray(payload)
        struct.pack_into('<I',data,prefix+8+offset,value)
        struct.pack_into('<I',data,prefix+4,zlib.crc32(data[prefix+8:prefix+8+length]))
        reject(census,data)
    frames = [load(PROOF/f'{n}.m1') for n in range(1,10)]
    # A v1 capture has no sampled alpha. The mesh remains useful for
    # inspection but cannot enter the static set even after a long hold.
    old = bytearray(payload[:24]+payload[prefix:])
    struct.pack_into('<I',old,4,1)
    held = unpack(census,old)
    require(held.scene.items[7].uncertain,'missing alpha treated as opaque')
    frozen = Revisions()
    for tick in range(1,5):
        frozen.advance(replace(held,scene=replace(held.scene,tick=tick)))
    require(len(frozen.static)==15 and not {(7,1),(12,1)} & frozen.static,
            'promoted missing alpha or held rigid child of a controller')
    revisions = Revisions()
    history = []
    for frame in frames:
        edits,(_,events) = revisions.advance(frame)
        history.append(edits)
        if frame.scene.tick==2:
            require({(direction,key[0]) for direction,kind,key,*_ in events if kind=='caster'}==
                    {(d,k) for k in (11,12) for d in ('old','new')},'missed pose footprint')
        if frame.scene.tick==3:
            require({(direction,key) for direction,kind,key,*_ in events
                     if kind=='caster' and key in revisions.static}==
                    {(d,k) for k in revisions.static for d in ('old','new')},
                    'promotion left a stale overlay')
    require([f.summary()['resolved'] for f in frames]==[1]*6+[0,0,1],'controller acceptance')
    require([f.summary()['unknown_casters'] for f in frames]==[0]*6+[2,1,0],'incomplete coverage')
    require([r['static'] for r in history[:6]]==[0,0,16,16,15,14],'promotion or retirement')
    require(history[4]['material']==1 and history[4]['geometry']==0 and
            history[5]['geometry']==1 and history[5]['material']==0,'mesh/material identity')
    require(frames[8].meshes[10].expected[-1]==(12,2),'retired generation')
    require(frames[6].meshes[11].issues&2 and frames[7].meshes[10].issues&16,'incomplete control')
    try:
        revisions.advance(frames[0])
    except ValueError:
        pass
    else:
        raise AssertionError('stale replay accepted')
    return frames,dict(native_jobs=[1,2,4,8],rejected_corrupt_pairs=13,history=history,
                       digest=sha256(b''.join(a+b for a,b in samples)).hexdigest())


def max_error(gpu,parts,eye):
    cpu = np.concatenate([skin(p) for p in parts])-eye
    result = gpu.positions(parts,eye)
    error = float(abs(cpu-result).max())
    require(error<1.e-5,'relative position error')
    return error


def pixels(a,b):
    return int(np.count_nonzero(np.any(a!=b,axis=2)))


def controls(gpu,frames):
    peak = max(max_error(gpu,f.parts,f.camera.eye) for f in frames)
    unchanged = []
    digests = []
    for i,f in enumerate(frames):
        rgba,z,stats = gpu.render(f.parts,f.camera,f.lights)
        require(np.isfinite(z).all() and np.count_nonzero(z)>.5*z.size and stats['textured_parts']==1,
                'empty or untextured scene')
        if 1<=i<=4:
            unchanged.append(stats['vertex_bytes_written']+stats['index_bytes_written'])
        if i==5:
            require(stats['vertex_bytes_written']>0 and stats['index_bytes_written']==0,
                    'edit with unchanged vertex count was missed')
        again,depth,_ = gpu.replay(f.camera,f.lights)
        require(np.array_equal(again,rgba) and np.array_equal(depth,z),'non-repeatable view')
        digests.append(sha256(z).hexdigest())
        if i in (0,4,8):
            Image.fromarray(rgba).save(PROOF/f'room-{i+1}.png')
    require(len(set(digests))>=8 and not any(unchanged),'pose did not move or repeated geometry')
    f = frames[4]
    original,z,_ = gpu.render(f.parts,f.camera,f.lights)
    b = viewpoint(f.camera,offset=(.2,.1,.05),yaw=-21,pitch=-6,pivot=5.)
    moved,moved_z,_ = gpu.replay(b,f.lights)
    back,back_z,_ = gpu.replay(f.camera,f.lights)
    require(pixels(original,moved)>10000 and np.array_equal(back,original) and
            np.array_equal(back_z,z) and not np.array_equal(moved_z,z),'camera replay')
    Image.fromarray(moved).save(PROOF/'orbit.png')
    unlit,depth,_ = gpu.replay(f.camera,[])
    require(pixels(unlit,original)>1000 and np.array_equal(depth,z),'point lights changed depth')
    opaque,depth,_ = gpu.render([p for p in f.parts if p.material.alpha!=1],f.camera,f.lights)
    require(pixels(opaque,original)>1000 and np.array_equal(depth,z),'alpha wrote opaque depth')
    return dict(poses=len(frames),peak_position_error_m=peak,unchanged_geometry_bytes=unchanged,
                first=frames[0].summary(),orbit_changed=pixels(moved,original),point_changed=pixels(unlit,original),
                blend_changed=pixels(opaque,original),rgba_sha256=sha256(original).hexdigest())


def body(gpu):
    result = body_assets.verify()
    origin = np.array([4.,0.,3576.])
    camera = Camera(origin+[2.8,0,.94],np.array([-1.,0,0]),np.array([0.,-1.,0]),
                    np.array([0.,0,1.]),.84,.05,30.)
    lamps = [Light(origin+[2.,-.8,2.1],(2.,1.4,.95),5.)]
    rest = body_assets.parts(origin)
    posed = body_assets.parts(origin,elbow=.8)
    peak = max(max_error(gpu,parts,camera.eye) for parts in (rest,posed))
    front,z,_ = gpu.render(rest,camera,lamps)
    bent,z2,stats = gpu.render(posed,camera,lamps)
    require(pixels(front,bent)>100 and np.count_nonzero(z!=z2)>100,'elbow pose not visible')
    require(stats['vertex_bytes_written']==stats['index_bytes_written']==0,'unnecessary body upload')
    Image.fromarray(front).save(PROOF/'rest.png')
    Image.fromarray(bent).save(PROOF/'elbow.png')
    coverage = []
    for i in range(6):
        _,depth,_ = gpu.render(body_assets.parts(origin,lod=i),camera,lamps)
        coverage.append(int(np.count_nonzero(depth)))
    require(min(coverage)>1000,'missing avatar LOD')
    return dict(result,peak_position_error_m=peak,elbow_changed=pixels(front,bent),lod_pixels=coverage)


def pressure(record):
    with tempfile.TemporaryDirectory(dir=TMP) as out:
        subprocess.run([TMP/'room_fixture.exe','4','--pressure'],cwd=out,check=True)
        path = Path(out)/'1.m1'
        large = load(path)
        summary = large.summary()
        require(summary['issues']['limit']==summary['unknown_casters']==1 and
                summary['parts']>19000 and summary['resolved']==1 and
                Revisions().advance(large)[0]['reset'],'overflow certified or lost scene')
        small = load(PROOF/'1.m1')
        with Renderer(960,540) as gpu:
            baseline,z,_ = gpu.render(small.parts,small.camera,small.lights)
            rgba,depth,stats = gpu.render(large.parts,large.camera,large.lights)
            require(stats['textures']==1024 and stats['draw_calls']==2 and
                    stats['opaque']+stats['blended']==summary['parts'] and
                    stats['vertex_bytes_written']+stats['index_bytes_written']>380*1024**2,
                    'incomplete large upload')
            require(np.array_equal(baseline,rgba) and np.array_equal(z,depth),'offscreen interference')
            again,depth,restored = gpu.render(small.parts,small.camera,small.lights)
            require(restored['textures']==1 and np.array_equal(baseline,again) and
                    np.array_equal(z,depth),'failed to restore small room')
            result = dict(spdx='GPL-3.0-or-later',device=gpu.info,
                          scope='Over-capacity synthetic room. Extra parts entirely behind the eye.',
                          census_bytes=path.stat().st_size,geometry_bytes=path.with_suffix('.m1g').stat().st_size,
                          summary=summary,layers=stats['textures'],calls=stats['draw_calls'],
                          identical_colour_and_depth=True,rgba_sha256=sha256(rgba).hexdigest(),
                          depth_sha256=sha256(z).hexdigest())
    print('PASS pressure',summary)
    if record:
        EVIDENCE.with_name('room-pressure.json').write_text(
            json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')


def verify(record):
    frames,transport = fixture()
    with Renderer(960,540) as gpu:
        result = dict(spdx='GPL-3.0-or-later',scope='Offscreen diagnostic, generated geometry and local packaged rest shapes. No in-world images or timing claims.',
                      device=gpu.info,transport=transport,room=controls(gpu,frames),classic=body(gpu),
                      materials=room_controls.verify(gpu))
    print('PASS',result['room'],result['classic'])
    if record:
        EVIDENCE.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    parser.add_argument('--pressure',action='store_true')
    args = parser.parse_args()
    verify(args.record)
    if args.pressure:
        pressure(args.record)
