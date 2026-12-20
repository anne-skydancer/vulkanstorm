# SPDX-License-Identifier: GPL-3.0-or-later
"""D24 parity under tilted projections with the private mesh comparison corpus."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

import numpy as np
from deferred_test import toolchain

HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[2]
TEMP=ROOT/'.fixture-tmp/m01'
sys.path.insert(0,str(HERE/'mesh_vertex'))
import real_faces

CONTROL='3d6a89975bd0f304ef3ee407a3067374e12e0418'


def pieces(src):
    # Oversized assets exceed the live sample budget. Preserve every
    # triangle and its winding in smaller independent test draws only.
    if len(src.positions)<=12288 and len(src.indices)<=49152:
        yield src.positions,src.indices
        return
    for i in range(0,len(src.indices),12288):
        used,local=np.unique(src.indices[i:i+12288],return_inverse=True)
        if not np.array_equal(used[local],src.indices[i:i+12288]):
            raise RuntimeError('triangle rebase changed the decoded stream')
        yield src.positions[used],local.astype('<u2')


def fixture(work):
    # The vertex streams are real. Placements and the four light views are
    # synthetic. Use the same raw streams even for assets with skin weights.
    faces,meta=real_faces._sample(real_faces.WORK/'production',raw=False)
    if len(faces)!=2000:
        raise RuntimeError('incomplete real-face fixture')
    rng=np.random.default_rng(20261220)
    oversized=sum(len(f.positions)>12288 or len(f.indices)>49152 for f in faces)
    chunks=[list(pieces(f)) for f in faces]
    count=sum(map(len,chunks))
    with (work/'input.bin').open('wb') as out:
        for i in range(4):
            group=[]
            def flush():
                if group:
                    out.write(struct.pack('<II',i,len(group)))
                    out.writelines(group)
                    group.clear()
            nv=ni=0
            for parts in chunks:
                rel=np.eye(4,dtype='f4')
                rot=rng.uniform(-np.pi,np.pi)
                c,s=np.cos(rot),np.sin(rot)
                rel[:3,:3]=np.array([[c,s,0],[-s,c,0],[0,0,1]])*rng.uniform(1,6,(3,1))
                rel[3,:3]=[133.22,92.17,[17.5,351.35,3576.24,4091.375][i]]
                rel[3,:2]+=rng.uniform(-1.5,1.5,2)
                clip=np.eye(4,dtype='f4')
                tilt=.38+i*.24
                ca,sa=np.cos(tilt),np.sin(tilt)
                clip[:3,:3]=np.array([[.8,-.6*ca,.6*sa],[.6,.8*ca,-.8*sa],[0,sa,ca]])/[4.,4.,11.]
                clip[3,:3]=-(rel[3,:3].astype('f8')@clip[:3,:3])
                for positions,indices in parts:
                    v,k=len(positions),len(indices)
                    if nv+v>12288 or ni+k>49152 or len(group)==16:
                        flush()
                        nv=ni=0
                    # Independent rounded float32 pair sums, as in LLMatrix4a.
                    pos=positions.copy()
                    pos[:,3]=1
                    baked=(pos[:,0:1]*rel[0]+pos[:,1:2]*rel[1])+(pos[:,2:3]*rel[2]+rel[3])
                    group.append(struct.pack('<II',v,k)+rel.tobytes()+clip.tobytes()+
                                 pos.tobytes()+baked.tobytes()+indices.tobytes())
                    nv+=v
                    ni+=k
            flush()
    return dict(sample_sha256=meta['sample_sha256'],source_faces=len(faces),split_faces=oversized,
                draws_per_view=count,indices_per_view=sum(len(f.indices) for f in faces),
                fixture_sha256=hashlib.sha256((work/'input.bin').read_bytes()).hexdigest())


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    toolchain()
    old=subprocess.check_output(['git','show',CONTROL+':experiments/llrender/proof/generated/sun_depth.inl'],cwd=ROOT)
    current=(HERE/'generated/sun_depth.inl').read_bytes().replace(b'\r\n',b'\n')
    # The live path adds a white fragment for targets with colour enabled.
    # The private comparison never links it. Pin everything else bytewise.
    current=re.sub(rb'inline constexpr char white\[\] = R"GLSL\(.*?\)GLSL";\n',b'',current,count=1,flags=re.S)
    if old.count(b'invariant gl_Position;\n')!=1 or old.replace(b'invariant gl_Position;\n',b'',1)!=current:
        raise RuntimeError('replay requires exactly one output qualifier change')
    vertex=re.search(rb'char project\[\] = R"GLSL\((.*?)\)GLSL";',old,re.S)[1]
    with tempfile.TemporaryDirectory(dir=TEMP,prefix='sun-replay-') as name:
        work=Path(name)
        meta=fixture(work)
        (work/'control.vert').write_bytes(vertex)
        cmd=work/'build.cmd'
        cmd.write_text('@echo off\nif not defined VCToolsInstallDir call "%RENDER_VCVARS%" x64 >nul\n'
                       'if errorlevel 1 exit /b 3\n'
                       'cl.exe /nologo /std:c++20 /EHsc /O2 /W4 /WX /wd4191 /I"%RENDER_GL_INCLUDE%" '
                       '/Fe:replay.exe "'+str(HERE/'sun_replay.cpp')+'" user32.lib gdi32.lib opengl32.lib\n'
                       'exit /b %errorlevel%\n')
        subprocess.run([cmd],cwd=work,check=True)
        gpu,driver,*rows=subprocess.check_output([work/'replay.exe'],cwd=work,text=True).splitlines()
    result=dict(spdx='GPL-3.0-or-later',scope='Real positions, synthetic rigid placements and light views, 512-square D24. No in-world result.',gpu=gpu,driver=driver,control=CONTROL,**meta,
                shader_sha256=hashlib.sha256((HERE/'generated/sun_depth.inl').read_bytes()).hexdigest(),
                original=[],candidate=[])
    for row in rows:
        mode,*fields=row.split()
        data=dict(zip(('view','batches','covered','faces','samples','different','pixels'),map(int,fields),strict=True))
        result[mode].append(data)
        print(mode,data)
    if len(rows)!=8 or len(result['original'])!=4 or len(result['candidate'])!=4:
        raise RuntimeError('missing comparisons')
    for i,(a,b) in enumerate(zip(result['original'],result['candidate'])):
        if (a['view']!=i or b['view']!=i or not b['covered'] or b['covered']!=b['batches']
            or b['faces']!=meta['draws_per_view']
            or any(a[k]!=b[k] for k in ('batches','covered','faces','samples')) or b['pixels'] or b['different']):
            raise RuntimeError('D24 comparison failed')
    if args.record:
        (HERE.parent/'evidence/sun-replay.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8',newline='\n')


if __name__=='__main__':
    main()
