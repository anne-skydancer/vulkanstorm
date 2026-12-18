# SPDX-License-Identifier: GPL-3.0-or-later
"""One attended room recording, followed by unattended local replay."""
import argparse
import csv
import json
from pathlib import Path
import shutil
import time

import avatar
import whole_report
import whole_events
from light_layouts import summarise
from observe import OUT, ROOM, file_hash, launch
from replay import require
from room import load
from room_replay import packets, replay
from tilt import trace

EVIDENCE = Path(__file__).resolve().parents[1]/'evidence/room-stream-startup.json'


def save(path,data):
    temp = path.with_suffix('.partial')
    temp.write_text(json.dumps(data,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    temp.replace(path)


def identity():
    # Keep both earlier images and all staged source shaders independently pinned.
    result = avatar.check()
    return dict(binary_sha256=file_hash(ROOM),world_vertex_sha256=result['world_vertex_sha256'],
                filter_sha256=result['filter_sha256'])


def qualify(folder):
    expected = identity()
    starts = []
    for n in range(2):
        run = folder/str(n)
        obs = json.loads((run/'observation.json').read_bytes())
        require(all(obs[k]==expected[k] for k in ('binary_sha256','world_vertex_sha256')),
                'staged identity changed')
        paths = packets(run)
        require(len(paths)==5 and all(not load(p).scene.world for p in paths),'startup samples')
        require((run/'packets/whole.bin').read_bytes()==b'M1WA\x01\x00\x00\x00' and
                not (run/'packets/avatar.csv').exists(),'wrong avatar capture protocol')
        require(obs['goodbye'] and obs['exit']==0 and not obs['failed_binary_loads']
                and obs['cache_files'] and len(obs['frames'])==6,'incomplete smoke')
        starts.append(dict(cache_read=obs['cache_metadata_read'],shader_cache_files=obs['cache_files'],
                           clean_exit=True,failed_binary_loads=0,
                           metadata=[file_hash(p) for p in paths],
                           geometry=[file_hash(p.with_suffix('.m1g')) for p in paths]))
    require(not starts[0]['cache_read'] and starts[1]['cache_read'],'cold and warm coverage')
    require(all(starts[0][k]==starts[1][k] for k in ('metadata','geometry')),'startup packet drift')
    save(EVIDENCE,dict(spdx='GPL-3.0-or-later',**expected,starts=starts,
                       scope='Isolated login screen. Empty geometry packets only. Live coverage pending.'))


def check():
    actual = identity()
    expected = json.loads(EVIDENCE.read_bytes())
    require(all(expected[k]==v for k,v in actual.items()),'unqualified geometry executable or shaders')
    print('Verified',ROOM,actual['binary_sha256'],flush=True)
    return actual


def analyse_lighting(folder):
    data = folder/'packets'
    if (data/'whole.bin').exists():
        report = whole_report.analyse(data/'whole.bin',folder/'whole')
        print('Full-avatar measurements',report['totals'],flush=True)
    fields = ('local_mode','utc_ms','start_steady_ms','end_steady_ms','spot_tiles','point_tiles','sample')
    frames = [{k:f[k] for k in fields} for f in trace((data/'angles.bin').read_bytes())]
    layouts = summarise((data/'layouts.bin').read_bytes(),frames)
    save(folder/'layouts.json',layouts)
    if (data/'whole.bin').exists():
        observed = {row['display'] for row in report['displays']}
        require(observed and min(observed)>0 and max(observed)<=len(frames),'invalid display join')
        missing = sorted(set(range(1,len(frames)+1))-observed)
        save(folder/'comparison.json',dict(avatar=report['totals'],main_displays=len(frames),
            missing_displays=missing,layout_counts=layouts['counts'],
            mesh_displays={f['sample']:i for i,f in enumerate(frames,1) if f['sample']}))
        whole_events.analyse(folder)
        return
    reads = data/'avatar.csv'
    with reads.open(newline='',encoding='ascii') as stream:
        samples = avatar.analyse(csv.DictReader(stream),frames)
    samples['input_sha256'] = {k:file_hash(data/k) for k in ('angles.bin','avatar.csv','layouts.bin')}
    samples['layout_counts'] = layouts['counts']
    samples['mesh_displays'] = {f['sample']:i for i,f in enumerate(frames,1) if f['sample']}
    save(folder/'comparison.json',samples)


def review(folder):
    info = json.loads((folder/'session.json').read_bytes())
    builds = (EVIDENCE,EVIDENCE.with_name('room-startup.json'))
    require(any(all(info[k]==pinned[k] for k in ('binary_sha256','world_vertex_sha256','filter_sha256'))
                for pinned in (json.loads(p.read_bytes()) for p in builds if p.is_file())),
            'wrong capture identity')
    # A missing paired light measurement must never prevent geometry replay.
    try:
        analyse_lighting(folder)
    except (ValueError,OSError,csv.Error,KeyError,TypeError) as exc:
        save(folder/'lighting-unavailable.json',dict(reason=str(exc)))
        print('Lighting comparison unavailable.',exc,flush=True)
    result = replay(folder,folder/'replay')
    print('Replayed',result['rendered'],'world samples.',folder,flush=True)


def record():
    info = check()
    OUT.mkdir(parents=True,exist_ok=True)
    require(shutil.disk_usage(OUT).free >= 24*1024**3,'less than 24 GiB free for whole-avatar capture')
    dest = OUT/time.strftime('%Y%m%d-%H%M%S-room')
    dest.mkdir()
    data = dest/'packets'
    print('Local recording folder',dest,flush=True)
    print('Sign in at the club. Keep the whole avatar visible from behind. Walk past the bar twice.',flush=True)
    print('Stay for about two minutes. Close normally. The full-avatar analysis and replay take several minutes.',
          flush=True)
    proc,args = launch(ROOM,dest/'private',world=True,recording=data,avatar=True)
    info.update(pid=proc.pid,args=args,capture='whole-avatar')
    save(dest/'session.json',info)
    completed = 0
    while proc.poll() is None:
        files = list(data.glob('*.m1'))
        if len(files)!=completed:
            completed = len(files)
            print('Committed packet pairs including startup',completed,flush=True)
        time.sleep(1)
    require(proc.returncode==0,f'viewer exited with {proc.returncode}. Original files retained at {dest}')
    review(dest)


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--qualify-starts',type=Path)
    mode.add_argument('--check-only',action='store_true')
    mode.add_argument('--analyse',type=Path)
    mode.add_argument('--launch',action='store_true')
    args = parser.parse_args()
    if args.qualify_starts:
        qualify(args.qualify_starts)
    elif args.analyse:
        review(args.analyse)
    elif args.check_only:
        check()
    else:
        record()
