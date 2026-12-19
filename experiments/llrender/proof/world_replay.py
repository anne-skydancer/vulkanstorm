# SPDX-License-Identifier: GPL-3.0-or-later
"""M4 world lists through native GL, compared to the unbatched M3 control."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile

import scene_replay as m3
from scene_replay import dt, check

TARGET = m3.OUT.with_name('world-replay.json')


def run(work):
    saved = json.loads(m3.OUT.read_bytes())
    rows, desc = m3.fixture(work)
    code = m3.shaders(work)
    check(desc == saved['scene'] and code == saved['code'], 'M3 assets or shaders changed')
    dt.toolchain()
    subprocess.run([dt.HERE/'scene_replay.cmd'],cwd=work,check=True)
    stats = {}
    depth = []
    ranges = sum(11-2*bool(mode&1)-bool(mode&2)-4*bool(mode&8) for mode,_,_ in rows.values())
    calls = sum(4-2*bool(mode&8) for mode,_,_ in rows.values())
    for mapping in ('coherent','flush'):
        for method in ('direct','world','pressure'):
            report = work/'submission.txt'
            if report.exists():
                report.unlink()
            check_depth = work/'world-depth.txt'
            if check_depth.exists():
                check_depth.unlink()
            record = m3.execute(work, rows, mapping, route=method)
            result = m3.analyse(work,rows)
            check(result['hashes']==saved['per_mapping']['hashes'], 'M3 tap changed',method,mapping)
            if method!='direct':
                expected = (calls-1,ranges-3,1) if method=='pressure' else (calls,ranges,0)
                check(tuple(map(int,report.read_text().split()))==expected,'incorrect indirect submission')
            else:
                check(not report.exists(),'direct control used the world route')
            if method=='world':
                samples, hits, *masks = map(int,check_depth.read_text().split())
                check(samples==544**2*6*9 and 0<hits<samples and masks==[63,0,2,0,63,0,0,2,63],
                      'incorrect fixed depth history')
                depth.append(dict(texels=samples,covered=hits,redraw_masks=masks,failed_submission=8,
                                  absolute_depth_budget=2.e-7))
            if not stats:
                first = result
            check(result==first,'device or mapping changed outputs')
            stats[method+'_'+mapping] = record
    check(len(depth)==2 and depth[0]==depth[1],'retained depth comparison')
    files = ('core/scene_lists.h','core/world_draws.h','core/world_history.h','core/world_submission.h',
             'core/light_work.h','core/texture_stream.h','core/material_family.h','core/lamp_plan.h',
             'proof/world_depth.h','gl46/api.h','gl46/device.h',
             'gl46/raster.h','gl46/upload_ring.h','proof/world_fixture.h','proof/scene_replay.cpp',
             'proof/scene_replay.cmd','proof/scene_replay.py','proof/world_replay.py')
    return dict(spdx='GPL-3.0-or-later',sources={p:dt.digest((dt.HERE.parent/p).read_bytes()) for p in files},
                reference=m3.OUT.name,scene=desc,frames=len(rows),taps=list(m3.CHANNELS),
                matching_world_taps=2*len(rows)*len(m3.CHANNELS),mismatches=0,
                pressure=dict(matching_taps=2*len(rows)*len(m3.CHANNELS),fallbacks_per_mapping=1,
                              additional_triangle_draws=3277,slot_bytes=65536),
                per_mapping=dict(original_draws=ranges,indirect_calls=calls,retained_depth=depth[0]),
                stats=stats,oracle=first['oracle'],analytic=first['analytic'],
                scope=['One indexed atlas and palette. Direct Firestorm shader subjects retain independent lists.',
                       'Exact comparison of all diagnostic outputs to the saved M3 hashes.',
                       'Call counts include only batched geometry, sun and alpha draws. Diagnostic packs wait.',
                       'Timing samples omit setup, retention and oracle passes. No viewer FPS inference.'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    dt.SCRATCH.mkdir(parents=True,exist_ok=True)
    os.environ['TEMP']=os.environ['TMP']=str(dt.SCRATCH)
    with tempfile.TemporaryDirectory(dir=dt.SCRATCH,prefix='m4-world-') as name:
        result = run(Path(name))
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print('PASS M4 world', result['matching_world_taps'], 'taps',result['per_mapping'])
