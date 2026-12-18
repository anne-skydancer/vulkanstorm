# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a disconnected LLVolume generator against the configured M1 dependencies."""
import argparse
from pathlib import Path
from hashlib import sha256
import json
import re
import subprocess
from xml.etree import ElementTree

import numpy as np
from PIL import Image

from replay import require
from room import Revisions, load, skin, unpack
from room_gpu import Renderer

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
BUILD = ROOT/'build-vc180-m1'
WORK = ROOT/'.fixture-tmp/m01'


def compile_probe():
    project = ElementTree.parse(BUILD/'newview/vulkanstorm-bin.vcxproj')
    config, = [e for e in project.findall('{*}ItemDefinitionGroup') if 'RelWithDebInfo' in e.get('Condition','')]
    cpp = config.find('{*}ClCompile')
    flags = ['/nologo','/std:c++20','/MD','/O2','/fp:fast','/EHsc','/bigobj','/permissive-','/arch:AVX2',
             '/Gy','/Gw','/W3','/external:W0','/DWIN32_LEAN_AND_MEAN=','/I'+str(ROOT/'indra/newview')]
    for attr,prefix in [('PreprocessorDefinitions','/D'),('AdditionalIncludeDirectories','/I')]:
        flags.extend(prefix+s for s in cpp.findtext('{*}'+attr).split(';')
                     if s and not s.startswith(('%','CMAKE_','WIN32_LEAN_AND_MEAN')))
    flags.extend('/external:I'+s for s in re.findall(r'/external:I "([^"]+)"',cpp.findtext('{*}AdditionalOptions')))
    internal = ['llcharacter','llmath','llcommon','llmeshoptimizer']
    libs = [BUILD/n/'RelWithDebInfo'/(n+'.lib') for n in internal]
    other = ['meshoptimizer','apr-1','aprutil-1','libexpat','zlib','libboost_fiber','libboost_context',
             'libboost_thread','libboost_filesystem','libboost_program_options','libboost_url']
    libs.extend(BUILD/'packages/lib/release'/(n+'.lib') for n in other)
    win = 'kernel32 user32 shell32 advapi32 ws2_32 mswsock psapi winmm netapi32 ole32 dbghelp rpcrt4 bcrypt'
    subprocess.run(['cl',*flags,HERE/'volume_probe.cpp','/link','/OPT:REF',*libs,
                    *(n+'.lib' for n in win.split())],check=True,cwd=WORK)


def exercise(record):
    out = WORK/'volume-probe'
    out.mkdir(exist_ok=True)
    subprocess.run([WORK/'volume_probe.exe'],cwd=out,check=True)
    history = Revisions()
    frames = []
    with Renderer(640,400) as renderer:
        for i in range(1,5):
            scene = load(out/f'{i}.m1')
            parts,camera,lights = scene.parts,scene.camera,scene.lights
            summary = scene.summary()
            require(summary['resolved']==1 and summary['points']==1 and not sum(summary['issues'].values())
                    and not summary['unknown_casters'] and not summary['absent_point_casters'],
                    'incomplete primitive capture')
            revision,_ = history.advance(scene)
            require(not revision['reset'] and not revision['geometry'] and not revision['material']
                    and revision['pose']==int(i>1) and revision['static']==3*int(i>=3),
                    'unexpected revision or promotion')
            cpu = np.concatenate([skin(p) for p in parts])-camera.eye
            gpu = renderer.positions(parts,camera.eye)
            error = float(np.abs(cpu-gpu).max())
            require(error<2.e-6,'skinning mismatch')
            rgba,depth,stats = renderer.render(parts,camera,lights)
            shared = (out/f'{i}.shared').read_bytes()
            require(len(shared)<(out/f'{i}.m1g').stat().st_size,'no stream savings')
            copy = unpack((out/f'{i}.m1').read_bytes(),shared)
            require(copy.scene.items==scene.scene.items and copy.summary()==summary,'dictionary drift')
            require(copy.meshes[3].parts[0].vertices is copy.meshes[5].parts[0].vertices,
                    'decoded geometry not shared')
            renderer.prepare(copy.parts,share=True)
            compact,z,info = renderer.replay(camera,lights)
            require(info['unique_streams']==10 and np.array_equal(compact,rgba) and np.array_equal(z,depth),
                    'shared draw drift')
            require(stats['blended']==6 and stats['draw_calls']==2 and
                    np.count_nonzero(depth)>5000 and np.isfinite(depth).all(),'draw coverage')
            unlit,z,_ = renderer.replay(camera,[])
            changed = int(np.count_nonzero(np.any(unlit!=rgba,axis=2)))
            require(np.array_equal(z,depth) and changed>100,'lamp isolation')
            opaque,z,_ = renderer.render([p for p in parts if p.material.alpha!=1],camera,lights)
            blended = int(np.count_nonzero(np.any(opaque!=rgba,axis=2)))
            require(np.array_equal(z,depth) and blended>100,'blend coverage or depth writes')
            again,z,_ = renderer.render(parts,camera,lights)
            require(np.array_equal(again,rgba) and np.array_equal(z,depth),'nonrepeatable replay')
            Image.fromarray(rgba).save(out/f'{i}.png')
            frames.append(dict(summary=summary,revision=revision,max_position_error_m=error,
                               lamp_pixels=changed,blend_pixels=blended,
                               rgba_sha256=sha256(rgba).hexdigest(),depth_sha256=sha256(depth).hexdigest()))
        require(len({x['depth_sha256'] for x in frames})==4,'stationary depth')
        report = dict(spdx='GPL-3.0-or-later',device=renderer.info,frames=frames,
                      scope='Offline LLVolume primitives and synthetic skin weights. No world data.')
    content = json.dumps(report,indent=2,allow_nan=False)+'\n'
    (out/'probe.json').write_text(content,encoding='utf-8',newline='\n')
    if record:
        (HERE.parent/'evidence/room-native.json').write_text(content,encoding='utf-8',newline='\n')
    print('PASS 4 poses,',summary['vertices'],'vertices,',summary['triangles'],
          'triangles, maximum error (m)',max(x['max_position_error_m'] for x in frames),out)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    compile_probe()
    exercise(args.record)
