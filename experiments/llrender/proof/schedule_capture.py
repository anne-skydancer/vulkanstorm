# SPDX-License-Identifier: GPL-3.0-or-later
"""One private manual-login walk. Compare pose coverage, then time ordinary draws."""
import argparse
import json
from pathlib import Path
import shutil
import time

from observe import OUT, POSE, ROOM, COMPLETE, file_hash, launch
from replay import require
import room_capture
import schedule_walk
import whole_report

EVIDENCE = Path(__file__).resolve().parents[1]/'evidence/schedule-startup.json'


def evidence(complete):
    return EVIDENCE.with_name('complete-startup.json') if complete else EVIDENCE


def identity(complete=False):
    if complete:
        prior = check()
        return dict(binary_sha256=file_hash(COMPLETE),world_vertex_sha256=prior['world_vertex_sha256'],
                    filter_sha256=prior['filter_sha256'],previous_sha256=prior['binary_sha256'])
    prior = room_capture.check()
    original = json.loads(EVIDENCE.with_name('room-startup.json').read_bytes())
    require(file_hash(ROOM.with_name('vulkanstorm-room.exe'))==original['binary_sha256'],
            'previous room diagnostic changed')
    return dict(binary_sha256=file_hash(POSE),world_vertex_sha256=prior['world_vertex_sha256'],
                filter_sha256=prior['filter_sha256'],previous_sha256=prior['binary_sha256'])


def qualify(folder,complete=False):
    expected = identity(complete)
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
        columns = (data/'schedule.csv').read_text(encoding='ascii').splitlines()[0].split(',')
        require(('full' in columns)==complete,'wrong scheduler mode')
        require(not list(data.glob('*.m1g')) and not (data/'avatar.csv').exists(),'unexpected probe')
        paths = sorted(data.glob('*.m1'))
        require(len(paths)==5 and obs['goodbye'] and obs['exit']==0 and not obs['failed_binary_loads']
                and obs['cache_files'] and len(obs['frames'])==6,'incomplete smoke')
        starts.append(dict(cache_read=obs['cache_metadata_read'],shader_cache_files=obs['cache_files'],
                           clean_exit=True,failed_binary_loads=0,metadata=[file_hash(p) for p in paths]))
    require(not starts[0]['cache_read'] and starts[1]['cache_read'],'cold and warm coverage')
    require(starts[0]['metadata']==starts[1]['metadata'],'startup packet drift')
    room_capture.save(evidence(complete),dict(spdx='GPL-3.0-or-later',**expected,starts=starts,
                       scope='Isolated login screen. Empty schedule and full-avatar streams only.'))


def check(complete=False):
    actual = identity(complete)
    expected = json.loads(evidence(complete).read_bytes())
    require(all(expected[k]==v for k,v in actual.items()),'unqualified scheduler build or shaders')
    print('Verified',COMPLETE if complete else POSE,actual['binary_sha256'],flush=True)
    return actual


def analyse(folder):
    info = json.loads((folder/'session.json').read_bytes())
    complete = info.get('capture')=='complete'
    pin = json.loads(evidence(complete).read_bytes())
    require(all(info[k]==pin[k] for k in ('binary_sha256','world_vertex_sha256','filter_sha256')),
            'wrong capture identity')
    if complete:
        import complete_walk
        result = complete_walk.analyse(folder)
    else:
        result = schedule_walk.analyse(folder)
    room_capture.save(folder/'comparison.json',result)
    print('Phases',list(result['phases']),'stale tiles',result['stale_tiles'],flush=True)
    if result['timing']:
        print('Moving intervals',result['timing']['moving'],flush=True)
    whole_report.analyse(folder/'packets/whole.bin',folder/'whole')
    print('Private report and maps ready',folder,flush=True)
    if complete:
        if result['back_projection']['paired']['paired_displays']:
            import whole_plot
            print(whole_plot.plot(folder),flush=True)
        print('Exhaustive coverage',result['coverage'],flush=True)
        require(result['verified'],'Incomplete shadow coverage '+str(result['issues']))
        return
    require(result['stale_tiles']==0 and not result['measurement_only_baseline'],'stale or absent schedule')
    require(result['whole']['without_skips']['paired_displays']>0,'no complete whole-avatar comparison')
    require(result['timing'] and result['timing']['moving']['intervals'],'no movement in timing phase')


def record(complete=False):
    info = check(complete)
    OUT.mkdir(parents=True,exist_ok=True)
    require(shutil.disk_usage(OUT).free >= 20*1024**3,'less than 20 GiB free')
    label = 'complete' if complete else 'pose'
    folder = OUT/time.strftime('%Y%m%d-%H%M%S-'+label)
    folder.mkdir()
    print('Private folder',folder,flush=True)
    print('Sign in manually. Keep the whole avatar visible from behind. Any clear route is fine.',flush=True)
    if complete:
        print('Allow the room and avatar to finish loading. Walk under the lights, then close normally. '
              'No timed phase change. Dense redraw can be slow.',flush=True)
    else:
        print('Full-pose comparisons stop at 100 seconds. Continue walking until three minutes, then close normally.',flush=True)
    proc,args = launch(COMPLETE if complete else POSE,folder/'private',world=True,recording=folder/'packets',avatar=True)
    room_capture.save(folder/'session.json',dict(info,pid=proc.pid,args=args,capture=label,
                                                 measure_seconds=None if complete else 100))
    rc = proc.wait()
    require(rc==0,f'viewer exited with {rc}. Files retained locally at {folder}')
    analyse(folder)


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--complete',action='store_true',help='exhaustive current-pose candidate')
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--qualify-starts',type=Path)
    mode.add_argument('--check-only',action='store_true')
    mode.add_argument('--analyse',type=Path)
    mode.add_argument('--launch',action='store_true')
    args = parser.parse_args()
    if args.qualify_starts:
        qualify(args.qualify_starts,args.complete)
    elif args.analyse:
        analyse(args.analyse)
    elif args.check_only:
        check(args.complete)
    else:
        record(args.complete)
