# SPDX-License-Identifier: GPL-3.0-or-later
"""Qualify direct and recorded prelogin starts of the isolated receiver viewer."""
import argparse
from pathlib import Path
import re
import subprocess
import time

import observe
from replay import require
import schedule_capture as capture


def layouts(report):
    sizes = {name:sorted(set(map(int,re.findall(
        rf'\bclass {name} \[sizeof = (\d+)\]',report)))) for name in ('LLPipeline','LLProjectorShadows')}
    fields = {name:sorted(set(int(v,16) for v in re.findall(
        rf'data \+0x([a-fA-F0-9]+) \[sizeof=1\] bool {name}\b',report)))
              for name in ('mInitialized','mShadersLoaded')}
    values = {**sizes,**fields}
    require(all(len(s)==1 for s in values.values()),f'incomplete or mixed viewer layouts {values}')
    return {key:v[0] for key,v in values.items()}


def verify_layout(exe=observe.RECEIVER):
    pdb = exe.with_suffix('.pdb')
    stem = {observe.PROJECTOR: observe.PHANTOM, observe.REUSE: observe.VIRTUAL,
            observe.MOTION: observe.VIRTUAL}.get(exe,exe).stem
    objects = exe.parents[1]/(stem+'.dir')/exe.parent.name
    require((objects/'cmake_pch.pch').is_file() and (objects/'llviewershadermgr.obj').is_file()
            and (objects/'pipeline.obj').is_file(), f'missing isolated object set {objects}')
    if exe in (observe.VIRTUAL,observe.REUSE,observe.MOTION):
        require((objects/'llprojectorshadows.obj').is_file(), 'missing virtual projector object')
    report = subprocess.check_output(['llvm-pdbutil','pretty','--classes',
        '--include-types=^LLPipeline$|^LLProjectorShadows$','--class-definitions=layout',
        '--class-recurse-depth=1',pdb],text=True,encoding='utf-8',errors='replace')
    return dict(layouts(report),objects=len(list(objects.glob('*.obj'))))


def check():
    pin = capture.verified_receiver()
    print(observe.RECEIVER, pin['binary_sha256'], flush=True)


def startup(exe,description):
    motion = exe==observe.MOTION
    reuse = motion or exe==observe.REUSE
    virtual = reuse or exe==observe.VIRTUAL
    projector = virtual or exe==observe.PROJECTOR
    phantom = projector or exe==observe.PHANTOM
    require(phantom or exe==observe.RECEIVER,'unknown receiver variant')
    parser = argparse.ArgumentParser(description=description)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--prelogin', action='store_true')
    mode.add_argument('--qualify', type=Path)
    args = parser.parse_args()
    if not (args.prelogin or args.qualify):
        return
    layout = verify_layout(exe)
    modes = dict(quality=True,receiver=True,phantom=phantom,projector=projector,virtual=virtual,
                 reuse=reuse,motion=motion)
    if reuse:
        capture.check_reuse_layout(layout)
    if args.prelogin:
        print('Verified layouts',layout,flush=True)
        label = time.strftime('%Y%m%d-%H%M%S')+'-'+exe.stem.removeprefix('vulkanstorm-')+'-login'
        print(observe.OUT/label, flush=True)
        observe.run(True,2,label,burst=2,avatar=True,**modes)
        args.qualify = observe.OUT/label
    capture.qualify(args.qualify,layout=layout,**modes)
    return layout


if __name__ == '__main__':
    startup(observe.RECEIVER,__doc__)
    check()
