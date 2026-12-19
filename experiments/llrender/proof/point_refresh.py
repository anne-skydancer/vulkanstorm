# SPDX-License-Identifier: GPL-3.0-or-later
"""Replacement without stale history. Repeat the pressure path with delayed votes."""
import argparse
import json
from pathlib import Path

from point_feedback import Feedback
from point_virtual import ORIGINAL, TARGET as BASE, Virtual, W, H, load_scene, motion
from replay import require

TARGET = BASE.with_name('point-refresh.json')


def run(folder):
    samples = []
    baseline = json.loads(BASE.read_bytes())
    original = json.loads(ORIGINAL.read_bytes())
    with Virtual(W,W) as gpu:
        queue = Feedback(gpu)
        for ref,control in zip(original['samples'],baseline['samples'],strict=True):
            tick = ref['tick']
            cam,height,_,_,_,lamps = load_scene(gpu,folder,ref)
            j = control['pressure_lamp_index']
            require(tick==control['tick'] and ref['geometry_sha256']==control['geometry_sha256'],
                    'capture changed')
            cases = {}
            for moving in (False,True):
                report = motion(gpu,cam,height,*lamps[j][:2],(tick,j),feedback=queue,move_lamp=moving)
                require(not queue.queued,'undrained feedback')
                change = report.pop('frames')[12]
                report['fresh_fine_pages'] = change['drawn']
                cases['translated' if moving else 'same_pose'] = report
                print(tick,j,moving,report,flush=True)
            samples.append(dict(tick=tick,index=j,**cases))
    return dict(spdx='GPL-3.0-or-later',device=gpu.info['device'],gl=gpu.info['gl'],
                vote_shader=queue.digest,resolve_shader=gpu.info['glsl_sha256']['visibility'],
                offset_m=[.18,-.07,0],priority_delay_frames=1,samples=samples)


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    flags = parser.add_mutually_exclusive_group()
    flags.add_argument('--record',action='store_true')
    flags.add_argument('--verify',action='store_true')
    args = parser.parse_args()
    result = run(args.folder)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    if args.verify:
        require(result==json.loads(TARGET.read_bytes()),'replacement trace changed')
