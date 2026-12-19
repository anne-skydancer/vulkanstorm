# SPDX-License-Identifier: GPL-3.0-or-later
"""Direct production proxy publication vs graphics-only UBO and six-slot batching."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile

import numpy as np

import proxy_crowd as fixture
from replay import require,sha

HERE = Path(__file__).resolve().parent
OUT = HERE.parent/'evidence/proxy_batch.json'
TMP = fixture.gpu.TMP
KEYS = ('requested','lights','faces','own_faces','triangles','pixels','covered','partial','stride')
TESTS = ('direct','one_upload','group6')


def distribution(ms):
    return dict(zip(('p05','median','p95'),np.round(np.percentile(ms,[5,50,95]),6).tolist()))


def report(meta,results):
    ns = np.asarray(results,dtype=float)
    require(ns.shape==(48,12) and np.isfinite(ns).all() and (ns>=0).all(),'timing layout')
    ms = ns.reshape(48,3,4)*1.e-6
    require(np.allclose(ms[:,:,0]+ms[:,:,1],ms[:,:,2],atol=.00005) and np.all(ms[:,:,2:]>0),
            'interval accounting')
    row = dict(work=meta,runs=48,results={})
    faces = meta['faces']
    for i,name in enumerate(TESTS):
        timing = {k:distribution(ms[:,i,j]) for j,k in enumerate(
            ('cpu_prepare_ms','cpu_dispatch_ms','cpu_total_ms','gpu_loop_ms')) if i or j>=2}
        timing.update(ubo_uploads=1 if i else faces,
                      ubo_bytes=(meta['stride'] if i else 64)*faces,
                      extra_output_bytes=5*6*544**2*4 if name=='group6' else 0)
        if i:
            for j,key in ((2,'cpu'),(3,'gpu')):
                saved = ms[:,0,j]-ms[:,i,j]
                timing[key+'_paired_saved_ms'] = distribution(saved)
                timing[key+'_faster_pairs'] = int(np.sum(saved>0))
        row['results'][name] = timing
    return row


def replay(folder):
    TMP.mkdir(exist_ok=True,parents=True)
    os.environ['TMP'] = os.environ['TEMP'] = str(TMP)
    view = fixture.crowd.HEADER.parent
    files = (Path(__file__),HERE/'proxy_batch.cpp',HERE/'proxy_pass_test.cpp',Path(fixture.__file__),
             Path(fixture.fitted.__file__),Path(fixture.crowd.__file__),HERE/'generated/proxy_caster.inl',
             view/'llproxypass.h',view/'llcompositegpu.h',view/'llproxygeometry.h',view/'llproxyfit.h',
             view/'llproxyclassic.h')
    with tempfile.TemporaryDirectory(dir=TMP,prefix='proxy-batch-') as name:
        work = Path(name)
        exe = work/'proxy_batch.exe'
        subprocess.run(['g++','-std=c++20','-O2','-Wall','-Wextra','-Werror','-Wno-cast-function-type',
                        '-I'+str(view),files[1],'-lopengl32','-lgdi32','-luser32','-o',exe],check=True,cwd=work)
        stream = work/'poses.bin'
        row = fixture.layout(folder,stream)
        lines = subprocess.check_output([exe,stream],text=True,cwd=work,timeout=120).splitlines()
    require(lines[-1]=='PASS 4.6 proxy batch','GL validation')
    records = []
    for line in lines:
        if line.startswith(('renderer ','version ')):
            key,value = line.split(' ',1)
            row[key] = value
        elif line.startswith('work '):
            records.append((dict(zip(KEYS,map(int,line.split()[1:]),strict=True)),[]))
        elif line.startswith('ns '):
            records[-1][1].append(list(map(float,line.split()[1:])))
    require([m['requested'] for m,_ in records]==[8,46,92],'pressure cases')
    prior = json.loads(fixture.TARGET.read_bytes())['results']
    require(all(records[1][0][k]==prior[k] for k in ('lights','faces','own_faces','triangles','pixels')),
            'direct workload changed from proxy-crowd')
    row.update(spdx='GPL-3.0-or-later',source_sha256={p.name:sha(p.read_bytes()) for p in files},
               measurements=[report(*r) for r in records],
               checks=['Direct llproxypass.h vs both alternatives before every timing workload.',
                       'Exact equality of every resolved R32UI pixel including empty votes and padding, '
                       'six published bounds, visibility distance, workload counters and state restoration.',
                       'Blank mask, stale frame and hostile GL state. Six warmups and 48 paired triplets '
                       'cycling the six possible orders. GPU query reads outside each timed triplet.'],
               scope=['Six recorded poses reused on the 60-person proxy-crowd grid with one fitted wearer. '
                      'Eight-lamp prefix, 46 original lamp sets, then a stress case adding a translated copy '
                      '(+0.17, -0.09, +0.11 metres) with fixed face bases.',
                      'Resident proxy geometry and identical generated graphics shaders. One-upload batches '
                      'aligned 64-byte per-face constants with one scoped GL restore per lamp. Group6 additionally '
                      'uses six independent outputs to share one state restore across up to six lamps in order.',
                      'CPU total includes selection, face constants, submission, reset and publication. '
                      'Separate CPU preparation for alternatives includes range selection and UBO packing. '
                      'Dispatch includes upload, draws and publication. GPU elapsed includes submission gaps.',
                      'Dummy consumer. Excludes real world rendering, light fragments, posing, scratch allocation, '
                      'geometry upload, correctness readbacks and viewer frame times. Results are per lamp loop.'])
    return row


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    evidence = replay(args.folder)
    for result in evidence['measurements']:
        print(result['work'])
        for key,row in result['results'].items():
            print(key,'CPU',row['cpu_total_ms'],'GPU',row['gpu_loop_ms'])
    if args.record:
        OUT.write_text(json.dumps(evidence,indent=2,allow_nan=False)+'\n',encoding='utf-8')
