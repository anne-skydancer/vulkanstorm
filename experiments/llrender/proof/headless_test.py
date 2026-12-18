# SPDX-License-Identifier: GPL-3.0-or-later
"""Cache one pinned WGL reference, then compare without creating any window."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

import numpy as np

import deferred_test as light
from vectors import check

ROOT = light.SCRATCH / 'headless-lights'
REFERENCE = ROOT / 'firestorm.rgba32f'
VENDORS = {'amd': 0x1002, 'nvidia': 0x10de}


def pinned():
    data = json.loads((light.HERE.parent/'evidence/deferred.json').read_text(encoding='utf-8'))
    check((light.ABS,light.REL) == (data['absolute_budget'],data['relative_budget']), 'budget changed')
    return data


def prepare(work, record):
    inputs = dict(light.scenes())
    light.write_inputs(work,list(inputs.values()))
    check(light.digest((work/'lights.bin').read_bytes()) == record['fixture_sha256'],
          'lighting inputs differ from pinned fixture')
    return list(inputs)


def capture(work, record, count):
    # This is the only mode that needs WGL. Never replace the reference on
    # a different driver, compiler or source result without explicit review.
    light.toolchain()
    source = light.prepare(work,all_counts=True)
    check(source == record['reference'], 'reference assembly changed')
    subprocess.run([light.HERE/'deferred.cmd','fast'],cwd=work,check=True,timeout=120)
    pixels, info = light.run(work,'oracle','coherent',count)
    expected = record['runs']['oracle_0_coherent']
    check(all(info[k] == expected[k] for k in ('device','gl','sha256')), 'unmatched reference',info)
    pending = work/'reference.bin'
    pending.write_bytes(pixels.tobytes())
    pending.replace(REFERENCE)
    print('Verified Firestorm capture', info['sha256'],REFERENCE)


def compare(names, ref, out):
    check(ref.shape==out.shape and np.isfinite(out).all(), 'shape or nonfinite pixels')
    coverage, delta, bad = light.differences(ref,out)
    # Discards are independent errors. Don't count the sentinel as radiance.
    delta[coverage] = 0
    bad &= ~coverage
    i,y,x,c = map(int,np.unravel_index(delta.argmax(),delta.shape))
    failures = {}
    for j,key in enumerate(names):
        if bad[j].any() or coverage[j].any():
            failures[key] = dict(coverage=int(coverage[j].sum()),colour=int(bad[j].sum()),
                                 max_abs=float(delta[j].max()))
    return dict(pixels=int(bad.size),coverage_mismatches=int(coverage.sum()),colour_mismatches=int(bad.sum()),
                max_abs=float(delta.max()),p99_abs=float(np.percentile(delta,99)),
                worst=dict(case=names[i],x=x,y=y,channel=c,expected=float(ref[i,y,x,c]),actual=float(out[i,y,x,c])),
                failures=failures)


def run(exe, work, arg):
    result = subprocess.run([exe,str(arg)],cwd=work,capture_output=True,text=True,timeout=120)
    log = result.stdout+'\n'+result.stderr
    check(result.returncode == 0 and 'VUID-' not in log and 'Validation Error' not in log
          and 'SYNC-HAZARD' not in log, 'Vulkan execution or validation failed',log)
    return result.stdout


def exercise(work, names, record, gpu):
    expected = record['runs']['oracle_0_coherent']
    raw = REFERENCE.read_bytes()
    check(light.digest(raw)==expected['sha256'], 'incorrect cached reference')
    ref = np.frombuffer(raw,'<f4').reshape(len(names),light.HEIGHT,light.WIDTH,4)
    light.toolchain(gl=False)
    subprocess.run([light.HERE/'headless.cmd'],cwd=work,check=True,timeout=120)
    manifest = light.compile_pass(work)
    exe = work/'headless.exe'
    output = dict(spdx='GPL-3.0-or-later', scope='Vulkan offscreen draws against saved Firestorm GL fragment output',
                  images=len(names), reference_sha256=expected['sha256'], reference_device=expected['device'],
                  reference_gl=expected['gl'], reference_commit=record['reference']['oracle'],
                  fixture_sha256=record['fixture_sha256'],absolute_budget=light.ABS,relative_budget=light.REL,
                  candidate=manifest,adapters=[])
    for line in run(exe,work,'list').splitlines():
        index,vendor,device,kind,name,driver = line.split('\t',5)
        if int(vendor) not in VENDORS.values() or (gpu and int(vendor)!=VENDORS[gpu]):
            continue
        if int(kind) not in (1,2):
            continue
        # Each run gets an empty directory and a separate process. Keep the
        # physical index and PCI IDs in the report, never a machine UUID.
        results = []
        for n in range(2):
            trial = work/f'gpu-{int(index)}-{n}'
            trial.mkdir()
            for item in ('lights.bin','vert.spv','frag.spv'):
                shutil.copyfile(work/item,trial/item)
            check(run(exe,trial,index).splitlines()==[line], 'physical adapter changed during run')
            results.append((trial/'linear.bin').read_bytes())
        out = np.frombuffer(results[0],'<f4').reshape(ref.shape)
        item = dict(index=int(index),name=name,driver=driver,vendor_id=hex(int(vendor)),device_id=hex(int(device)),
                    adapter_type='integrated' if int(kind)==1 else 'discrete',
                    repeat_identical=results[0]==results[1],sha256=light.digest(results[0]),**compare(names,ref,out))
        print(name,'coverage',item['coverage_mismatches'],'colour',item['colour_mismatches'],
              'max abs',item['max_abs'],'repeat',item['repeat_identical'],flush=True)
        output['adapters'].append(item)
        (ROOT/f'{int(vendor):04x}-{int(device):04x}-{int(index)}.rgba32f').write_bytes(results[0])
    check(output['adapters'], 'no matching physical adapter found',gpu)
    report = ROOT/('result-'+gpu+'.json' if gpu else 'result.json')
    report.write_text(json.dumps(output,indent=2,sort_keys=True,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(report)
    check(all(a['repeat_identical'] and not a['failures'] for a in output['adapters']),
          'headless comparison failed',report)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--capture',action='store_true',help='create the hash-checked reference using WGL')
    mode.add_argument('--gpu',choices=VENDORS,help='require a specific hardware vendor for the headless run')
    args = parser.parse_args()
    ROOT.mkdir(exist_ok=True,parents=True)
    with tempfile.TemporaryDirectory(dir=ROOT) as folder:
        os.environ['TEMP'] = os.environ['TMP'] = folder
        work = Path(folder)
        record = pinned()
        names = prepare(work,record)
        if args.capture:
            capture(work,record,len(names))
        else:
            check(REFERENCE.exists(),'run once with --capture on the original WGL system')
            exercise(work,names,record,args.gpu)
