# SPDX-License-Identifier: GPL-3.0-or-later
"""One private manual-login walk. Compare pose coverage, then time ordinary draws."""
import argparse
import json
from pathlib import Path
import shutil
import time

from observe import OUT, POSE, ROOM, file_hash, launch
from replay import require
import room_capture
import schedule_walk
import whole_report

EVIDENCE = Path(__file__).resolve().parents[1]/'evidence/schedule-startup.json'


def identity():
    prior = room_capture.check()
    original = json.loads(EVIDENCE.with_name('room-startup.json').read_bytes())
    require(file_hash(ROOM.with_name('vulkanstorm-room.exe'))==original['binary_sha256'],
            'previous room diagnostic changed')
    return dict(binary_sha256=file_hash(POSE),world_vertex_sha256=prior['world_vertex_sha256'],
                filter_sha256=prior['filter_sha256'],previous_sha256=prior['binary_sha256'])


def qualify(folder):
    expected = identity()
    starts = []
    for i in range(2):
        run = folder/str(i)
        obs = json.loads((run/'observation.json').read_bytes())
        require(all(obs[k]==expected[k] for k in ('binary_sha256','world_vertex_sha256')),
                'unmatched startup')
        data = run/'packets'
        require((data/'whole.bin').read_bytes()==b'M1WA\x01\0\0\0' and
                (data/'layouts.bin').stat().st_size==0 and
                not schedule_walk.schedule((data/'schedule.csv').read_bytes(),0),
                'missing schedule or unexpected world recording')
        require(not list(data.glob('*.m1g')) and not (data/'avatar.csv').exists(),'unexpected probe')
        paths = sorted(data.glob('*.m1'))
        require(len(paths)==5 and obs['goodbye'] and obs['exit']==0 and not obs['failed_binary_loads']
                and obs['cache_files'] and len(obs['frames'])==6,'incomplete smoke')
        starts.append(dict(cache_read=obs['cache_metadata_read'],shader_cache_files=obs['cache_files'],
                           clean_exit=True,failed_binary_loads=0,metadata=[file_hash(p) for p in paths]))
    require(not starts[0]['cache_read'] and starts[1]['cache_read'],'cold and warm coverage')
    require(starts[0]['metadata']==starts[1]['metadata'],'startup packet drift')
    room_capture.save(EVIDENCE,dict(spdx='GPL-3.0-or-later',**expected,starts=starts,
                       scope='Isolated login screen. Empty schedule and full-avatar streams only.'))


def check():
    actual = identity()
    expected = json.loads(EVIDENCE.read_bytes())
    require(all(expected[k]==v for k,v in actual.items()),'unqualified scheduler build or shaders')
    print('Verified',POSE,actual['binary_sha256'],flush=True)
    return actual


def analyse(folder):
    info = json.loads((folder/'session.json').read_bytes())
    pin = json.loads(EVIDENCE.read_bytes())
    require(all(info[k]==pin[k] for k in ('binary_sha256','world_vertex_sha256','filter_sha256')),
            'wrong capture identity')
    result = schedule_walk.analyse(folder)
    room_capture.save(folder/'comparison.json',result)
    print('Phases',list(result['phases']),'stale tiles',result['stale_tiles'],flush=True)
    if result['timing']:
        print('Moving intervals',result['timing']['moving'],flush=True)
    whole_report.analyse(folder/'packets/whole.bin',folder/'whole')
    print('Private report and maps ready',folder,flush=True)
    require(result['stale_tiles']==0 and not result['measurement_only_baseline'],'stale or absent schedule')
    require(result['whole']['without_skips']['paired_displays']>0,'no complete whole-avatar comparison')
    require(result['timing'] and result['timing']['moving']['intervals'],'no movement in timing phase')


def record():
    info = check()
    OUT.mkdir(parents=True,exist_ok=True)
    require(shutil.disk_usage(OUT).free >= 20*1024**3,'less than 20 GiB free')
    folder = OUT/time.strftime('%Y%m%d-%H%M%S-pose')
    folder.mkdir()
    print('Private folder',folder,flush=True)
    print('Sign in manually. Keep the whole avatar visible from behind. Walk past the bar repeatedly.',flush=True)
    print('Full-pose comparisons stop at 100 seconds. Continue walking until three minutes, then close normally.',flush=True)
    proc,args = launch(POSE,folder/'private',world=True,recording=folder/'packets',avatar=True)
    room_capture.save(folder/'session.json',dict(info,pid=proc.pid,args=args,capture='pose',measure_seconds=100))
    rc = proc.wait()
    require(rc==0,f'viewer exited with {rc}. Files retained locally at {folder}')
    analyse(folder)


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
        analyse(args.analyse)
    elif args.check_only:
        check()
    else:
        record()
