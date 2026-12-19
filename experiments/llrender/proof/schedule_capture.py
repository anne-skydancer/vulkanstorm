# SPDX-License-Identifier: GPL-3.0-or-later
"""One private manual-login walk. Compare pose coverage, then time ordinary draws."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import time

from observe import (OUT, POSE, ROOM, COMPLETE, QUALITY, RECEIVER, PHANTOM, PROJECTOR, VIRTUAL,
                     REUSE, MOTION, REPO, file_hash, launch)
from replay import require
import room_capture
import schedule_walk
import whole_report

EVIDENCE = Path(__file__).resolve().parents[1]/'evidence/schedule-startup.json'
QUALITY_BUILD = EVIDENCE.with_name('quality-policy.json')


def variant(complete=False, quality=False):
    require(not (complete and quality),'select one diagnostic')
    if quality:
        return 'quality',QUALITY
    return ('complete',COMPLETE) if complete else ('pose',POSE)


def evidence(complete=False, quality=False):
    label,_ = variant(complete,quality)
    return EVIDENCE if label=='pose' else EVIDENCE.with_name(label+'-startup.json')


def identity(complete=False, quality=False):
    _,exe = variant(complete,quality)
    if complete or quality:
        # Check the prior diagnostic against its own immutable startup pin.
        prior = check(complete=quality)
        return dict(binary_sha256=file_hash(exe),world_vertex_sha256=prior['world_vertex_sha256'],
                    filter_sha256=prior['filter_sha256'],previous_sha256=prior['binary_sha256'])
    prior = room_capture.check()
    original = json.loads(EVIDENCE.with_name('room-startup.json').read_bytes())
    require(file_hash(ROOM.with_name('vulkanstorm-room.exe'))==original['binary_sha256'],
            'previous room diagnostic changed')
    return dict(binary_sha256=file_hash(POSE),world_vertex_sha256=prior['world_vertex_sha256'],
                filter_sha256=prior['filter_sha256'],previous_sha256=prior['binary_sha256'])


def shader_set(*,phantom=False):
    """Include the entire viewer shader tree, including unstaged or extra files."""
    relative = Path('app_settings/shaders')
    source,stage = REPO/'indra/newview'/relative,QUALITY.parent/relative
    names = sorted(p.relative_to(source) for p in source.rglob('*.glsl'))
    require(names and names==sorted(p.relative_to(stage) for p in stage.rglob('*.glsl')),
            'staged shader inventory differs')
    if phantom:
        vertex = Path('class1/deferred/localShadow.vert')
        for root in (source,stage):
            require([p.relative_to(root).as_posix() for p in root.rglob('*.vert')]==[vertex.as_posix()],
                    f'unexpected vertex shader inventory in {root}')
        names = sorted([*names,vertex])
    digest = hashlib.sha256()
    for path in names:
        content = (source/path).read_bytes()
        require(content==(stage/path).read_bytes(),f'staged shader changed {path}')
        sha = hashlib.sha256(content)
        digest.update(path.as_posix().encode()+b'\0'+sha.digest())
        if phantom and path==vertex:
            require(content.strip(),'empty local shadow shader')
            local_shadow = sha.hexdigest()
    if phantom:
        return dict(shader_files=len(names),shader_sha256=digest.hexdigest(),local_shadow_sha256=local_shadow)
    return dict(glsl_files=len(names),glsl_sha256=digest.hexdigest())


def quality_build():
    actual = dict(**identity(quality=True),**shader_set())
    pin = json.loads(QUALITY_BUILD.read_bytes())
    require(all(pin[k]==v for k,v in actual.items()),'quality executable or shader set changed')
    return actual


def quality_preflight(launch_requested=False):
    build = quality_build()
    if not evidence(quality=True).exists():
        if not launch_requested:
            print('Offline build verified',build['binary_sha256'],
                  'Direct and recorded login checks pending. No viewer launched.',flush=True)
            return
        import observe
        label = time.strftime('%Y%m%d-%H%M%S-quality-login')
        print('Checking the ordinary start and both recorded starts in isolated profiles. '
              'No sign-in during these checks.',flush=True)
        observe.run(True,2,label,burst=2,avatar=True,quality=True)
        qualify(OUT/label,quality=True)
    return check(quality=True)


def receiver_build():
    pin = quality_build()
    pin.update(previous_sha256=pin['binary_sha256'],binary_sha256=file_hash(RECEIVER))
    require(pin['previous_sha256']!=pin['binary_sha256'],'receiver binary aliases old build')
    return pin


def verified_receiver():
    pin = receiver_build()
    saved = json.loads(EVIDENCE.with_name('receiver-startup.json').read_bytes())
    require(all(saved[k]==v for k,v in pin.items()) and saved['receiver_enabled'] and
            saved['direct_current_pose'] and saved['recorded_current_pose'], 'unqualified receiver build')
    return pin


def phantom_build():
    pin = verified_receiver()
    binary = file_hash(PHANTOM)
    require(binary not in (pin['binary_sha256'],pin['previous_sha256']),'phantom binary aliases old build')
    pin.update(previous_sha256=pin['binary_sha256'],binary_sha256=binary,**shader_set(phantom=True))
    require(pin['shader_files']==pin['glsl_files']+1,'unexpected phantom shader count')
    return pin


def projector_build():
    pin = phantom_build()
    previous = json.loads(EVIDENCE.with_name('phantom-startup.json').read_bytes())
    require(all(previous[k]==v for k,v in pin.items()) and previous['precision_enabled'],
            'previous precision viewer or staged shaders changed')
    binary = file_hash(PROJECTOR)
    require(binary not in (pin['binary_sha256'],pin['previous_sha256']), 'projector binary aliases old build')
    return dict(pin, previous_sha256=pin['binary_sha256'], binary_sha256=binary)


def virtual_build():
    pin = projector_build()
    previous = json.loads(EVIDENCE.with_name('projector-startup.json').read_bytes())
    prior = json.loads(EVIDENCE.with_name('phantom-startup.json').read_bytes())
    require(all(previous[k]==v for k,v in pin.items()) and previous['projector_enabled'] and
            previous['precision_enabled'] and previous['receiver_enabled'] and
            previous['direct_current_pose'] and previous['recorded_current_pose'] and
            previous['layout']==prior['layout'] and [s['cache_read'] for s in previous['starts']]==[False,True],
            'previous projector viewer or staged shaders changed')
    binary = file_hash(VIRTUAL)
    require(binary not in (pin['binary_sha256'],pin['previous_sha256']), 'virtual binary aliases old build')
    return dict(pin, previous_sha256=pin['binary_sha256'], binary_sha256=binary)


def reuse_build():
    pin = virtual_build()
    previous = json.loads(EVIDENCE.with_name('virtual-startup.json').read_bytes())
    require(all(previous[k]==v for k,v in pin.items()) and previous['virtual_enabled'] and
            previous['projector_enabled'] and previous['precision_enabled'] and previous['receiver_enabled'] and
            previous['direct_current_pose'] and previous['recorded_current_pose'] and
            [s['cache_read'] for s in previous['starts']]==[False,True],
            'previous virtual viewer or staged shaders changed')
    binary = file_hash(REUSE)
    require(binary not in (pin['binary_sha256'],pin['previous_sha256']), 'reuse binary aliases old build')
    return dict(pin, previous_sha256=pin['binary_sha256'], binary_sha256=binary)


def check_reuse_layout(layout):
    previous = json.loads(EVIDENCE.with_name('virtual-startup.json').read_bytes())
    require(layout==previous['layout'], 'reused objects require the virtual viewer layout')


def check_reuse_receipt(saved,pin):
    check_reuse_layout(saved.get('layout'))
    flags = ('receiver_enabled','precision_enabled','projector_enabled','virtual_enabled','reuse_enabled',
             'direct_current_pose','recorded_current_pose','upload_checked')
    starts = saved['starts']
    require(all(saved.get(k)==v for k,v in pin.items()) and all(saved.get(k) is True for k in flags) and
            [s['cache_read'] for s in starts]==[False,True] and
            all(s['clean_exit'] and not s['failed_binary_loads'] and s['shader_cache_files'] and
                len(s['metadata'])==5 for s in starts) and starts[0]['metadata']==starts[1]['metadata'],
            'unqualified reuse viewer or changed staged shaders')


def motion_build():
    pin = reuse_build()
    check_reuse_receipt(json.loads(EVIDENCE.with_name('reuse-startup.json').read_bytes()),pin)
    binary = file_hash(MOTION)
    require(binary not in (pin['binary_sha256'],pin['previous_sha256']), 'motion binary aliases old build')
    return dict(pin, previous_sha256=pin['binary_sha256'], binary_sha256=binary)


def qualify(folder,complete=False,quality=False,*,receiver=False,phantom=False,projector=False,virtual=False,
            reuse=False,motion=False,layout=None):
    require(not receiver or (quality and not complete),'wrong receiver startup mode')
    require(not phantom or (receiver and layout),'wrong phantom startup mode or missing layout')
    require(not projector or phantom,'projector requires precision checks')
    require(not virtual or projector,'virtual requires projector checks')
    require(not reuse or virtual,'reuse requires virtual checks')
    require(not motion or reuse,'motion requires reuse checks')
    if reuse:
        check_reuse_layout(layout)
    expected = (motion_build() if motion else reuse_build() if reuse else virtual_build() if virtual else
                projector_build() if projector else phantom_build() if phantom else
                receiver_build() if receiver else identity(complete,quality))
    starts = []
    if quality:
        direct = json.loads((folder/'direct/observation.json').read_bytes())
        require(not receiver or direct.get('receiver_enabled') is True,'receiver missing on ordinary start')
        require(not phantom or direct.get('precision_enabled') is True,'precision missing on ordinary start')
        require(not projector or direct.get('projector_enabled') is True,'projector fix missing on ordinary start')
        require(not virtual or direct.get('virtual_enabled') is True,'virtual pages missing on ordinary start')
        require(not reuse or direct.get('reuse_enabled') is True,'avatar reuse missing on ordinary start')
        require(not motion or (direct.get('motion_enabled') is True and direct.get('upload_probe_absent') is True
                               and direct.get('upload_checked') is False),
                'motion validation missing or upload probe ran on ordinary start')
        require(direct.get('capture')=='direct' and direct.get('recording') is False and
                direct.get('current_pose') is True and not (folder/'direct/packets').exists() and
                all(direct[k]==v for k,v in expected.items()) and direct['goodbye'] and
                direct['exit']==0 and not direct['failed_binary_loads'] and len(direct['frames'])==6,
                'missing ordinary start or wrong direct shadow policy')
    for i in range(2):
        run = folder/str(i)
        obs = json.loads((run/'observation.json').read_bytes())
        require(not receiver or obs.get('receiver_enabled') is True,'receiver missing on recorded start')
        require(not phantom or obs.get('precision_enabled') is True,'precision missing on recorded start')
        require(not projector or obs.get('projector_enabled') is True,'projector fix missing on recorded start')
        require(not virtual or obs.get('virtual_enabled') is True,'virtual pages missing on recorded start')
        require(not reuse or (obs.get('reuse_enabled') is True and obs.get('upload_checked') is True),
                'avatar reuse or rigged upload failed on recorded start')
        require(not motion or obs.get('motion_enabled') is True,'motion validation missing on recorded start')
        require((obs.get('capture')=='quality')==quality,'wrong startup variant')
        keys = expected if quality else ('binary_sha256','world_vertex_sha256')
        require(all(obs[k]==expected[k] for k in keys),'unmatched startup')
        data = run/'packets'
        require((data/'whole.bin').read_bytes()==b'M1WA\x01\0\0\0' and
                (data/'layouts.bin').stat().st_size==0 and
                not schedule_walk.schedule((data/'schedule.csv').read_bytes(),0),
                'missing schedule or unexpected world recording')
        columns = (data/'schedule.csv').read_text(encoding='ascii').splitlines()[0].split(',')
        require(('full' in columns)==(complete or quality),'wrong scheduler mode')
        if quality:
            from quality_work import FIELDS
            require(obs.get('recording') is True and obs.get('current_pose') is True,
                    'wrong recording shadow policy')
            require(set(FIELDS).issubset(columns),'missing point and caster counters')
        require(not list(data.glob('*.m1g')) and not (data/'avatar.csv').exists(),'unexpected probe')
        paths = sorted(data.glob('*.m1'))
        require(len(paths)==5 and obs['goodbye'] and obs['exit']==0 and not obs['failed_binary_loads']
                and obs['cache_files'] and len(obs['frames'])==6,'incomplete smoke')
        starts.append(dict(cache_read=obs['cache_metadata_read'],shader_cache_files=obs['cache_files'],
                           clean_exit=True,failed_binary_loads=0,metadata=[file_hash(p) for p in paths]))
    require(not starts[0]['cache_read'] and starts[1]['cache_read'],'cold and warm coverage')
    require(starts[0]['metadata']==starts[1]['metadata'],'startup packet drift')
    receipt = dict(spdx='GPL-3.0-or-later',**expected,starts=starts,
                   scope='Isolated login screen. Empty schedule and full-avatar streams only.')
    if quality:
        receipt.update(direct_current_pose=True,recorded_current_pose=True)
    if receiver:
        receipt.update(receiver_enabled=True)
        if layout:
            receipt.update(layout=layout)
        if phantom:
            receipt.update(precision_enabled=True)
        name = 'phantom-startup.json' if phantom else 'receiver-startup.json'
        if projector:
            receipt.update(projector_enabled=True)
            name = 'projector-startup.json'
        if virtual:
            receipt.update(virtual_enabled=True)
            name = 'virtual-startup.json'
        if reuse:
            receipt.update(reuse_enabled=True,upload_checked=True)
            name = 'reuse-startup.json'
        if motion:
            receipt.update(motion_enabled=True,direct_without_upload_probe=True)
            name = 'motion-startup.json'
        room_capture.save(EVIDENCE.with_name(name),receipt)
    else:
        room_capture.save(evidence(complete,quality),receipt)


def check(complete=False,quality=False):
    actual = identity(complete,quality)
    expected = json.loads(evidence(complete,quality).read_bytes())
    require(all(expected[k]==v for k,v in actual.items()),'unqualified scheduler build or shaders')
    if quality:
        require(expected.get('direct_current_pose') and expected.get('recorded_current_pose'),
                'missing ordinary or recorded policy check')
    print('Verified',variant(complete,quality)[1],actual['binary_sha256'],flush=True)
    return actual


def analyse(folder,expected_capture=None):
    info = json.loads((folder/'session.json').read_bytes())
    label = info.get('capture')
    require(label in ('pose','complete','quality') and expected_capture in (None,label),
            'wrong diagnostic capture')
    complete,quality = label=='complete',label=='quality'
    pin = json.loads(evidence(complete,quality).read_bytes())
    keys = ('binary_sha256','world_vertex_sha256','filter_sha256')
    if quality:
        keys += ('previous_sha256',)
        prior = json.loads(evidence(complete=True).read_bytes())
        require(pin['previous_sha256']==prior['binary_sha256'],'wrong complete diagnostic pin')
    require(all(info[k]==pin[k] for k in keys),'wrong capture identity')
    if complete or quality:
        import complete_walk
        result = complete_walk.analyse(folder)
        if quality:
            from quality_work import workload
            counts = workload((folder/'packets/schedule.csv').read_bytes())
            result['quality_work'] = counts
            print('Live shadow workload',counts,flush=True)
            if counts['failed_repairs']:
                result['issues']['failed_point_repairs'] = counts['failed_repairs']
                result['verified'] = False
    else:
        result = schedule_walk.analyse(folder)
    room_capture.save(folder/'comparison.json',result)
    print('Phases',list(result['phases']),'stale tiles',result['stale_tiles'],flush=True)
    if result['timing']:
        print('Moving intervals',result['timing']['moving'],flush=True)
    whole_report.analyse(folder/'packets/whole.bin',folder/'whole')
    print('Private report and maps ready',folder,flush=True)
    if complete or quality:
        if result['back_projection']['paired']['paired_displays']:
            import whole_plot
            print(whole_plot.plot(folder),flush=True)
        print('Exhaustive coverage',result['coverage'],flush=True)
        require(result['verified'],'Incomplete shadow coverage '+str(result['issues']))
        return
    require(result['stale_tiles']==0 and not result['measurement_only_baseline'],'stale or absent schedule')
    require(result['whole']['without_skips']['paired_displays']>0,'no complete whole-avatar comparison')
    require(result['timing'] and result['timing']['moving']['intervals'],'no movement in timing phase')


def record(complete=False,quality=False):
    info = quality_preflight(launch_requested=True) if quality else check(complete)
    OUT.mkdir(parents=True,exist_ok=True)
    require(shutil.disk_usage(OUT).free >= 20*1024**3,'less than 20 GiB free')
    label,exe = variant(complete,quality)
    folder = OUT/time.strftime('%Y%m%d-%H%M%S-'+label)
    folder.mkdir()
    print('Private folder',folder,flush=True)
    print('Sign in manually. Keep the whole avatar visible from behind. Any clear route is fine.',flush=True)
    if complete or quality:
        print('Allow the room and avatar to finish loading. Walk under the lights, then close normally. '
              'No timed phase change. Dense redraw can be slow.',flush=True)
    else:
        print('Full-pose comparisons stop at 100 seconds. Continue walking until three minutes, then close normally.',flush=True)
    proc,args = launch(exe,folder/'private',world=True,recording=folder/'packets',avatar=True)
    room_capture.save(folder/'session.json',dict(info,pid=proc.pid,args=args,capture=label,
                                                 measure_seconds=None if complete or quality else 100))
    rc = proc.wait()
    require(rc==0,f'viewer exited with {rc}. Files retained locally at {folder}')
    analyse(folder,label)


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    diagnostic = parser.add_mutually_exclusive_group()
    diagnostic.add_argument('--complete',action='store_true',help='exhaustive current-pose candidate')
    diagnostic.add_argument('--quality',action='store_true',help='point shadow quality with exhaustive current pose')
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--qualify-starts',type=Path)
    mode.add_argument('--check-only',action='store_true')
    mode.add_argument('--analyse',type=Path)
    mode.add_argument('--launch',action='store_true')
    args = parser.parse_args()
    if args.qualify_starts:
        qualify(args.qualify_starts,args.complete,args.quality)
    elif args.analyse:
        label = variant(args.complete,args.quality)[0] if args.complete or args.quality else None
        analyse(args.analyse,label)
    elif args.check_only:
        if args.quality:
            quality_preflight()
        else:
            check(args.complete)
    else:
        record(args.complete,args.quality)
