# SPDX-License-Identifier: GPL-3.0-or-later
"""Feed a reconstructed 60-person room through the actual C++ lamp pass."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

import numpy as np

import proxy_fitted_self as fitted
from proxy_fitted_self import crowd, gpu
from replay import require,sha

HERE=Path(__file__).parent
TARGET=HERE.parent/'evidence/proxy-crowd.json'


def layout(folder,path):
    poses,heights,origin,census=crowd.inputs(folder)
    local,_=fitted.prepare(folder)
    for pose,fit in zip(poses,local,strict=True):
        pose['fitted']=fit['proxy']
    people=crowd.place(poses,heights,origin,np.asarray(census.eye))
    pages,stats=crowd.layout(people,census)
    lamps={}
    for page in pages:
        lamps.setdefault(page.lamp,[]).append(page.face)
    sizes=[]
    with path.open('wb') as out:
        def put(*values):
            out.write(np.asarray(values,'<u4').tobytes())
        put(len(people))
        for index,person in enumerate(people):
            v,t=poses[person.k]['fitted' if index==25 else 'proxy']
            sizes.append(len(t))
            put(len(v),len(t))
            out.write((v@person.rotation+person.shift).astype('<f4').tobytes())
            out.write(t.astype('<u4').tobytes())
        put(len(lamps))
        for values in lamps.values():
            put(len(values))
            out.write(np.asarray(values,'<f4').tobytes())
    return dict(layout=stats,triangles_per_crowd_wearer=sizes[0],local_triangles=sizes[25])


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    gpu.TMP.mkdir(parents=True,exist_ok=True)
    view=crowd.HEADER.parent
    files=(HERE/'proxy_pass_test.cpp',Path(__file__),Path(fitted.__file__),Path(crowd.__file__),
           HERE/'generated/proxy_caster.inl',view/'llproxypass.h',crowd.HEADER,
           view/'llproxyfit.h',view/'llproxyclassic.h')
    with tempfile.TemporaryDirectory(dir=gpu.TMP) as tmp:
        path=Path(tmp)/'poses.bin'
        row=layout(args.folder,path)
        exe=Path(tmp)/'pass.exe'
        subprocess.run(['g++','-std=c++20','-O2','-Wall','-Wextra','-Werror','-Wno-cast-function-type',
                        '-I'+str(view),files[0],'-lopengl32','-lgdi32','-luser32','-o',exe],check=True)
        text=subprocess.check_output([exe,path],text=True)
        print(text)
        lines=[l for l in text.splitlines() if l.startswith('timing ')]
        require(len(lines)==1 and 'PASS 4.6 core' in text,'incomplete direct bench')
        result=json.loads(lines[0][7:])
    row.update(spdx='GPL-3.0-or-later',source_sha256={f.name:sha(f.read_bytes()) for f in files},
               results=result,scope=[
                'Six recorded poses on a synthetic 10 by 6 grid. Camera-relative lamp census and candidate faces from crowd_raster.py.',
                'One warmed fitted wearer and 59 shell wearers. Same caveats as proxy-fitted-self.json and crowd-raster.json.',
                'Actual llproxypass.h reset, face selection, draw, resolve, publish, restore and generated Slang shaders.',
                'Timestamps bracket the light loop. Resident posed geometry and a dummy consumer. Excludes real camera and world selection, cache builds, skinning, uploads, static shadows, light fragment shading and presentation.',
                'GPU elapsed includes any submission gaps. Offline diagnostic context. No frame rate claim.'])
    if args.record:
        TARGET.write_text(json.dumps(row,indent=2,allow_nan=False)+'\n',encoding='utf-8')
