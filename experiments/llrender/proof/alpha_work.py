# SPDX-License-Identifier: GPL-3.0-or-later
"""Test stochastic accumulation work on procedural layers and optional whole wearer poses."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import tempfile

import alpha_inputs
import numpy as np
from transmission_test import build

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
REPO = ROOT.parents[1]
OUT = ROOT / 'evidence/alpha-work.json'
TMP = REPO / '.fixture-tmp/m01'
SHADERS = ROOT / 'shaders'
SOURCES = [HERE/name for name in ('alpha_work.py','alpha_work.cpp','alpha_fixture.h','alpha_inputs.py',
                                  'transmission_test.py','schedule_triangles.py','room.py')]
SOURCES += [SHADERS/name for name in ('alpha_work.slang','stochastic.slang','material_response.slang','coverage.slang')]
SOURCES += [ROOT/'core/alpha_visibility.h',ROOT/'core/stochastic.h',ROOT/'gl46/context_win32.h',
            ROOT/'gl46/api.h',REPO/'indra/newview/llstochasticstate.h',REPO/'indra/newview/llstochasticbluenoise.h']
ROUTES = ('baseline','gated','early','compact','covered','selected')
FIELDS = ('draws','retained','triangles','omitted','weighted_samples','attenuated_samples',
          'lost_highlight_control','lost_glass_control')
PART = np.dtype([('tint','<f4',4),('id','<u4',4),('first','<u4'),('count','<u4')])


def compile_fixture(work):
    for entry,bindings in [('project',[]),('occluder',[4]),('total',[4]),('depth8',[0,4]),
                           ('reference',[4,5]),('gated',[4,5]),('early',[4,5]),('brokenGloss',[4,5]),
                           ('coveredTotal',[4]),('coveredDepth',[0,4]),('coveredLight',[4,5]),
                           ('screen',[]),('inspect',[1,2,3])]:
        src = 'stochastic' if entry in ('screen','inspect') else 'alpha_work'
        stage = 'vert' if entry in ('project','screen') else 'frag'
        text = build(work,SHADERS/(src+'.slang'),entry,bindings,stage,fullscreen=entry=='screen',
                     spirv_capability='spvImageGatherExtended' if 5 in bindings else None)
        if ('early_fragment_tests' in text) != (entry in ('early','coveredTotal','coveredLight')):
            raise RuntimeError('unexpected early-test policy')
        if entry in ('depth8','coveredDepth') and ('gl_PrimitiveID' not in text or 'gl_SampleMask[0]' not in text):
            raise RuntimeError('lost stochastic depth coverage')
        if 'early_fragment_tests' in text and any(x in text for x in ('gl_FragDepth','gl_SampleMask')):
            raise RuntimeError('depth or coverage side effect in colour shader')
        if ('discard' in text) != (entry in ('occluder','depth8','coveredDepth','coveredTotal','coveredLight')):
            raise RuntimeError('unexpected discard behaviour in '+entry)
        (work/entry).write_text(text)
    exe=work/'alpha_work.exe'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-O2','-Wno-cast-function-type',
                    HERE/'alpha_work.cpp','-lopengl32','-lgdi32','-luser32','-o',exe],cwd=work,check=True)
    return exe


def packet(work,xyz,normals,uv,indices,parts,textures):
    vertices=np.column_stack((xyz,normals,uv)).astype('<f4')
    if not np.isfinite(vertices).all() or not np.isfinite(parts['tint']).all():
        raise ValueError('bad geometry')
    if textures.shape[1:]!=(64,64,4) or textures.dtype!=np.uint8:
        raise ValueError('bad texture data')
    with (work/'scene.bin').open('wb') as f:
        np.array([len(vertices),len(indices),len(parts),len(textures)],'<u4').tofile(f)
        vertices.tofile(f)
        np.asarray(indices,'<u4').tofile(f)
        parts.tofile(f)
        textures.tofile(f)


def layers(work):
    # Moving, overlapping cards with gaps, clear and reflected glass.
    rng=np.random.default_rng(216)
    n=256
    parts=np.zeros(n+1,dtype=PART)
    textures=np.full((4,64,64,4),255,dtype='u1')
    textures[0,:,:,3]=0
    textures[1,::2,:,3]=0
    textures[2,:,:,3]=rng.integers(0,256,(64,64))
    textures[3,:,:,3]=96
    corners=np.array([[-1,-1],[1,-1],[1,1],[-1,1]])
    pos,normals=[],[]
    for i in range(n+1):
        centre=rng.uniform(-.9,.9,2) if i else [-.55,0.]
        size=rng.uniform(.09,.31) if i else .45
        xy=centre+corners*size
        z=rng.uniform(.25,.9) if i else .12
        pos.extend(np.column_stack((xy,np.full(4,z))))
        normals.extend([[0,0,-1 if i%5 else 1]]*4)
        bits=(8 | (1 if i%7==0 else 0) | (2 if i%17==0 else 0)) if i else 0
        parts[i]=([.75,.4,.9,.42],[i%4,17*i,23,bits],i*6,6)
    uv=np.tile((corners+1)*.5,(n+1,1))
    indices=(np.arange(n+1)[:,None]*4+[0,1,2,0,2,3]).ravel()
    packet(work,pos,normals,uv,indices,parts,textures)


def wearer(work,pose,reflective):
    # Orthographic full-body fit, alternating front/back. Normals stay in
    # the light frame. Both sides are rasterized. No camera visibility cull.
    xyz=pose['xyz'].copy()
    xyz-=(xyz.min(axis=0)+xyz.max(axis=0))*.5
    xyz*=.94/np.abs(xyz).max()
    xyz[:,2]=.5+xyz[:,2]*(.45 if pose['tick']%2==0 else -.45)
    p=pose['parts']
    rows=np.zeros(len(p),dtype=PART)
    rows['first']=p['first']
    rows['count']=p['count']
    rows['tint']=p['base']
    rows['id'][:,0]=p['layer']
    rows['id'][:,1]=np.arange(len(p))+53
    rows['id'][:,2]=pose['tick']
    mask=p['alpha']==2
    rows['tint'][mask,0]=p['cutoff'][mask]
    rows['id'][mask,3]=4
    blend=p['alpha']==1
    rows['id'][blend,3]=8 | int(reflective) | ((p['flags'][blend]&1)<<1) | ((p['glow'][blend]>0).astype('u4')<<4)
    # Zero tint is already omitted in the ordinary live path. No inference
    # from unresolved alpha records. Preserve the remaining submission order.
    use=(p['base'][:,3]>0) & (p['alpha']!=3)
    packet(work,xyz,pose['normal'],pose['uv'],pose['indices'],rows[use],pose['textures'])
    return dict(geometry=pose['geometry_sha256'],total_triangles=len(pose['indices'])//3,
                unresolved_nonzero=int(p['count'][(p['alpha']==3)&(p['base'][:,3]>0)].sum())//3,
                missing_swatch_triangles=int(p['count'][blend & use & (p['captured']==0)].sum())//3)


def execute(exe,control,timing):
    lines=subprocess.check_output([exe,'scene.bin','control' if control else 'wearer',
                                   'time' if timing else 'check'],cwd=exe.parent,timeout=120,text=True)
    device,gl,counts,*samples=lines.splitlines()
    result=dict(zip(FIELDS,map(int,counts.split()),strict=True))
    if not result['weighted_samples'] or not result['attenuated_samples']:
        raise RuntimeError('empty alpha')
    times={}
    if timing:
        rows=np.array([s.split() for s in samples],dtype=float)
        if rows.shape!=(504,4) or not np.isfinite(rows).all() or (rows[:,1:]<=0).any():
            raise RuntimeError('invalid timer samples')
        for size,series in zip(('512','256'),np.split(rows,2),strict=True):
            times[size]={}
            for i,route in enumerate(ROUTES):
                part=series[series[:,0]==i,1:]
                if len(part)!=42:
                    raise RuntimeError('unbalanced timer samples')
                values=np.column_stack((part,part.sum(axis=1)))
                times[size][route]=dict(zip(('total_alpha','depth','accumulation','all_three'),
                                            np.percentile(values,[50,95],axis=0).T.round(6).tolist()))
    return device,gl,result,times


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    options=parser.add_mutually_exclusive_group()
    options.add_argument('--verify',action='store_true')
    options.add_argument('--record',action='store_true')
    parser.add_argument('--room',type=Path)
    args=parser.parse_args()
    if args.record and not args.room:
        parser.error('Recording requires the six-pose source')
    TMP.mkdir(parents=True,exist_ok=True)
    os.environ['TMP']=os.environ['TEMP']=os.environ['TMPDIR']=str(TMP)
    hashes={p.relative_to(REPO).as_posix():sha256(p.read_bytes().replace(b'\r\n',b'\n')).hexdigest()
            for p in SOURCES}
    evidence=dict(spdx='GPL-3.0-or-later',source_sha256_lf=hashes,samples_per_scene=512*512*8,
                  equal_routes=['repeat',*ROUTES[1:]],sample_mismatches=0)
    timings={}
    with tempfile.TemporaryDirectory(dir=TMP,prefix='alpha-work-') as name:
        work=Path(name)
        exe=compile_fixture(work)
        layers(work)
        device,gl,result,times=execute(exe,True,args.record)
        evidence.update(device=device,gl=gl,control=result)
        timings['control']=times
        print('control',result,[t['all_three'][0] for t in times.get('512',{}).values()],flush=True)
        if args.room:
            evidence['poses']={}
            for pose in alpha_inputs.poses(args.room):
                for shiny in [False,True]:
                    key=str(pose['tick'])+('-reflective' if shiny else '-matte')
                    metadata=wearer(work,pose,shiny)
                    gpu,driver,result,times=execute(exe,False,args.record)
                    if device!=gpu or gl!=driver or result['triangles']!=115895:
                        raise RuntimeError('unexpected replay')
                    evidence['poses'][key]=dict(**metadata,**result)
                    timings[key]=times
                    print(key,result['weighted_samples'],result['omitted'],
                          [t['all_three'][0] for t in times.get('512',{}).values()],flush=True)
    if args.record:
        evidence['gpu_ms']=dict(warmups=5,observations=42,columns=['p50','p95'],results=timings)
        OUT.write_text(json.dumps(evidence,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    if args.verify:
        prior=json.loads(OUT.read_bytes())
        prior.pop('gpu_ms')
        if not args.room:
            prior.pop('poses')
        if evidence!=prior:
            raise RuntimeError('alpha evidence changed')
    print('PASS 8x accumulation, transmission and D24 comparisons')


if __name__=='__main__':
    main()
