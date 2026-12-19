# SPDX-License-Identifier: GPL-3.0-or-later
"""Native bounded GL lighting on the mixed room and optional peak recorded layout."""
import argparse
from collections import Counter
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile

import numpy as np

import lamp_pool
import mixed_inputs
import mixed_world
from replay import sha
from transmission_test import build
from vectors import check


HERE = Path(__file__).resolve().parent
OUT = HERE.parent/'evidence/lamp-replay.json'
TMP = lamp_pool.TMP
CONTROL, WARM, SAMPLES = 16, 8, 32
SHAPE = (2,4,192,256,4)
PUBLIC = [(0.,0.),(2.,1.7),(1.6,.8),(.6,1.4),(.91,1.),(0.,0.)]*4
FIELDS = ('lights','faces','fixed_faces','fixed_draws','moving_lights','moving_faces','uploads',
          'surface_draws','packets','lamp_reads','overwrites')
TOL = 8.e-6


def peak():
    # Keep insertion order, including incomplete original face sets. Only
    # transfer aperture data, never a record identifier or a wall clock.
    best = []
    for _,data,_ in lamp_pool.recordings():
        for _,_,_,lights in lamp_pool.layouts(data):
            if len(lights) > len(best):
                best = [(0.,0.) if point else (math.tan(.5*f)*r,math.tan(.5*f))
                        for (point,_),(f,r,_) in lights.items()]
    check(len(best) == 305,'unexpected peak layout')
    return best


def programs(tmp):
    code = mixed_world.programs(tmp)
    for entry, slots in dict(packetLight=[0,1,2,3,4,6,7,8,9,11,12,15],
                             packetGlass=[0,1,2,3,4,6,7,8,9,13,15],
                             packetAdd=[0,1,15]).items():
        src = build(tmp,'../shaders/mixed_world.slang',entry,slots,'frag',
                    spirv_capability=None if entry=='packetAdd' else 'spvImageGatherExtended')
        check(src.count('textureGather(')==(0 if entry=='packetAdd' else 5),'per-lamp read count',entry)
        path = tmp/(entry+'.frag')
        path.write_bytes(src.encode())
        code[entry] = dict(glsl460=mixed_world.digest(path),spirv15=mixed_world.digest(tmp/'test.spv'))
    return code


def execute(tmp, method, slots, width, mapping, frames):
    output = subprocess.check_output([tmp/'lamp_replay.exe','layout.txt',method,str(slots),str(width),
                                     mapping,str(frames)],cwd=tmp,text=True,timeout=240)
    gpu, gl, *data = output.splitlines()
    rows = np.array([s.split() for s in data],np.int64)
    check(rows.shape==(frames,14) and np.array_equal(rows[:,0],np.arange(frames)),'counter rows')
    frames_out = min(CONTROL,frames)+int(frames>CONTROL)
    images = np.fromfile(tmp/'frame.raw',dtype='<f4').reshape(frames_out,*SHAPE)
    check(np.isfinite(images).all(),'non-finite sample')
    result = dict(device=gpu,gl=gl,slots=slots,width=width,mapping=mapping)
    if method=='original':
        return images[0],result
    check((rows[:,10]==rows[:,1]*2).all() and (rows[:,7]==(rows[:,1]>0)).all(), 'lost light or pose')
    check((rows[:,11]==np.maximum(0,rows[:,1]-slots)).all(),'overwrites')
    result['image_bytes'] = 2*256*192*(9*16+4)+544**2*((slots+8)*24+32)
    result['controls'] = {key:rows[:CONTROL,i].tolist() for i,key in enumerate(FIELDS,1)}
    if frames>CONTROL+WARM:
        timed=rows[CONTROL+WARM:]
        check(len(timed)==SAMPLES and np.min(timed[:,-2:])>0,'timer data')
        result['steady'] = {key:int(timed[:,i].sum()) for i,key in enumerate(FIELDS,1)}
        result['timing_ms'] = {k:dict(zip(('median','p95'),np.percentile(timed[:,i]/1e6,[50,95]).round(6)))
                               for k,i in (('cpu',-2),('gpu',-1))}
    return images,result


def compare(test,control):
    check(test.shape==control.shape and np.array_equal(test[:,:,:2].view('<u4'),control[:,:,:2].view('<u4')),
          'geometry, coverage or depth changed')
    errors = {}
    for i,channel in ((2,'hdr'),(3,'occlusion_sums')):
        delta = np.abs(test[:,:,i]-control[:,:,i])
        relative = delta/(1+np.abs(control[:,:,i]))
        check(relative.max()<=TOL,'light discrepancy',channel,relative.max(),
              np.unravel_index(relative.argmax(),relative.shape))
        errors[channel] = dict(absolute=float(delta.max()),scaled=float(relative.max()))
    return errors


def analyse(images,original):
    active = original[:,0,:,:,3]!=0
    original[:,3]=(1-original[:,3])*active[...,None]
    original_error = compare(images[:1],original[None])
    ids = images[:,:,0,:,:,3]
    wearer = (ids==7)|(ids==8)
    counts = wearer.sum(axis=(2,3))
    check((counts>0).all(),'missing wearer')
    sums=images[:,:,3]
    hdr=images[:,:,2]
    check(float(sums.min())>=-TOL*320 and np.min(hdr)>=-TOL,'bad light range')
    check(np.array_equal(images[7,:,3],np.zeros_like(sums[7])),'empty light set')
    check(np.max(np.abs(sums[9,...,1::2]))==0 and np.max(np.abs(sums[10,...,::2]))==0,'shadow bypass')
    check(np.array_equal(sums[9,...,::2],sums[8,...,::2]) and
          np.array_equal(sums[10,...,1::2],sums[8,...,1::2]),'cross-layer contamination')
    check(np.array_equal(sums[3],sums[4]),'slide affected visibility')
    check(np.array_equal(sums[8],sums[11]),'glass affected visibility')
    stable = ~wearer[1] & ~wearer[2]
    check(np.array_equal(images[1,:,1][stable],images[2,:,1][stable]) and
          np.array_equal(sums[1,...,::2][stable],sums[2,...,::2][stable]),
          'static receiver changed with avatar pose')
    compare(images[5:6],images[6:7])
    compare(images[5:6],images[8:9])
    changed = {}
    for a,b,feature in ((1,2,'pose'),(2,3,'rotation'),(3,4,'slide'),(4,5,'mask'),
                        (8,9,'self_shadow'),(8,10,'fixed_shadow'),(8,11,'glass_order')):
        seen = np.max(np.abs(hdr[a,...,:3]-hdr[b,...,:3]),axis=-1)>.0001
        check(seen.any(),'inactive feature',feature)
        count = int((seen & wearer[a] & wearer[b]).sum())
        if feature in ('self_shadow','fixed_shadow'):
            check(count,'inactive avatar shadow',feature)
        changed[feature]=dict(all=int(seen.sum()),avatar=count)
    check(np.array_equal(sums[2,...,:2],sums[3,...,:2]) and
          not np.array_equal(sums[2,...,2:],sums[3,...,2:]),'projector rotation isolation')
    check(all(np.any(images[i,:,1]!=images[i-1,:,1]) for i in range(12,17)),'inactive pose sequence')
    return dict(original_error=original_error,locations_per_comparison=int(np.prod(ids.shape)),
                wearer_samples_per_comparison=int(counts.sum()),wearer_samples_by_eye=counts.sum(axis=0).tolist(),
                changed=changed)


def replay(tmp, shapes, room):
    sizes = mixed_inputs.generate(tmp/'mesh.bin',room)
    (tmp/'layout.txt').write_text(str(len(shapes))+'\n'+''.join(f'{x} {y}\n' for x,y in shapes))
    faces = Counter(6 if x==0 else 1 if max(x,y)<=1.05 else 1+2*int(x>1)+2*int(y>1) for x,y in shapes)
    original,driver = execute(tmp,'original',0,1,'coherent',1)
    cases = [('reference','direct',8,1,'coherent'),('resident','shared',len(shapes),8,'coherent'),
             ('pressure','shared',288 if room else 12,8,'flush')]
    if not room:
        cases += [('single','shared',1,8,'flush'),('retry','retry',24,8,'flush'),
                  ('unbatched','shared',24,1,'coherent')]
    result = dict(geometry=sizes,lamps=len(shapes),layouts={str(k):v for k,v in sorted(faces.items())},
                  faces=sum(k*v for k,v in faces.items()),methods={})
    for label,method,slots,width,mapping in cases:
        images,status=execute(tmp,method,slots,width,mapping,CONTROL+WARM+SAMPLES)
        check((status['gl'],status['device'])==(driver['gl'],driver['device']),'device changed')
        check(status['controls']['faces'][1:]==[0 if i==7 else result['faces'] for i in range(1,16)],
              'layout coverage')
        if label=='reference':
            reference=images
            result['analysis']=analyse(images,original)
        else:
            status['difference']=compare(images,reference)
            if label in ('single','unbatched'):
                check(np.array_equal(images.view('<u4'),reference.view('<u4')),'single-lamp path changed')
            if label=='resident':
                resident=images
                check(status['steady']['fixed_faces']==0 and status['controls']['fixed_faces'][3]==5,
                      'retention or projection failure')
            if label=='retry':
                check(np.array_equal(images.view('<u4'),resident.view('<u4')),'retry changed output')
        result['methods'][label]=status
        print('PASS',len(shapes),label,status['timing_ms'],status.get('difference',{}),flush=True)
    return result


def run(room):
    files = ('core/lamp_pool.h','core/world_history.h','core/light_work.h','core/world_proxy.h',
             'core/mixed_submission.h','gl46/lamp_queue.h','gl46/mixed_queue.h','gl46/moving_depth.h',
             'proof/mixed_fixture.h','proof/mixed_inputs.py','proof/mixed_world.py','proof/lamp_replay.py',
             'proof/lamp_pool.py','proof/lamp_replay.cpp','shaders/mixed_world.slang')
    hashes = {p:sha((HERE.parent/p).read_bytes().replace(b'\r\n',b'\n')) for p in files}
    with tempfile.TemporaryDirectory(dir=TMP,prefix='lamp-replay-') as name:
        tmp = Path(name)
        code=programs(tmp)
        subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-Wno-cast-function-type',
                        '-O2',HERE/'lamp_replay.cpp','-lopengl32','-lgdi32','-luser32',
                        '-o',tmp/'lamp_replay.exe'],cwd=tmp,check=True)
        result = dict(spdx='GPL-3.0-or-later',source_sha256_lf=hashes,programs=code,
                      interior=512,guard=16,moving_samples=8,moving_reads=4,warmup=WARM,samples=SAMPLES,
                      limit_abs_over_one_plus_abs=TOL,public=replay(tmp,PUBLIC,None),
                      scope=['Two 256x192 views of the mixed room with the same ordered lights.',
                             'Direct draws all eligible casters separately for each view and shades one lamp per packet.',
                             'Shared draws use reduced posed geometry with bounded fixed and moving arrays.',
                             'The optional private case combines peak recorded apertures and six separate recorded '
                             'wearer poses. Lamp transforms, materials, movement and surrounding room are synthetic.',
                             'Timed translation includes reduced pose generation and the fixture vertex transform. '
                             'Import, source animation, fitting, readback and presentation are excluded.'])
        if room:
            result['recorded']=replay(tmp,peak(),room)
        return result


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    mode=parser.add_mutually_exclusive_group()
    mode.add_argument('--record',action='store_true')
    mode.add_argument('--verify',action='store_true')
    parser.add_argument('--room',type=Path,help='Optional six-pose observation, also requires all M1LT sources')
    args=parser.parse_args()
    if args.record and not args.room:
        parser.error('Recording the complete result needs --room')
    TMP.mkdir(parents=True,exist_ok=True)
    os.environ['TMP']=os.environ['TEMP']=os.environ['TMPDIR']=str(TMP)
    result=run(args.room.resolve(strict=True) if args.room else None)
    if args.record:
        OUT.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    if args.verify:
        expected=json.loads(OUT.read_bytes())
        if not args.room:
            expected.pop('recorded')
        for doc in (result,expected):
            for name in ('public','recorded') if args.room else ('public',):
                for method in doc[name]['methods'].values():
                    method.pop('timing_ms')
        check(result==expected,'lamp replay evidence changed')


if __name__=='__main__':
    main()
