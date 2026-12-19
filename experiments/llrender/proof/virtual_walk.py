# SPDX-License-Identifier: GPL-3.0-or-later
"""Review the two 19 December local shadow sessions using anonymous block totals."""
import argparse
from collections import Counter
from datetime import datetime
import json
from pathlib import Path
from statistics import median

import shadow_work as sw
from replay import require

TARGET = Path(__file__).resolve().parents[1]/'evidence'/'virtual-walk.json'


def stamp(line):
    return int(datetime.fromisoformat(line[:20]).timestamp())


def fields(line, tag, names):
    row = line.split(tag, 1)[1].split(' cpuMs=')[0]
    values = {k:int(v) for k,v in (pair.split('=') for pair in row.split())}
    require(set(names.split()) == values.keys() and min(values.values()) >= 0, tag)
    return Counter(values)


def summarize(blocks):
    work = sum((b['work'] for b in blocks), Counter())
    updates, timings = work['frames'], work['timed']
    require(updates > 0 and timings > 0, 'missing work or GPU timings')
    fixed = sum(work['fixed.'+k] for k in sw.KINDS)
    poses = work['calls.pose']
    def mean(value):
        return round(value/updates, 4)
    gpu = {k:work['gpuNs.'+k]/timings/1e6 for k in sw.STAGES}
    result = dict(updates=updates, timed=timings, unavailable=work['missed'],
                  fixed_calls=fixed, pose_calls=poses,
                  fixed_per_update=mean(fixed), pose_per_update=mean(poses),
                  pose_by_family={k:mean(work['poses.'+k]) for k in sw.KINDS},
                  gpu_ms={k:round(v,5) for k,v in gpu.items()},
                  fixed_gpu_ms=round(sum(gpu.values())-gpu['pose'],5),
                  total_gpu_ms=round(sum(gpu.values()),5),
                  cpu_draw_ms={k:mean(work['cpuMs.'+k]) for k in sw.STAGES},
                  fixed_repeated=work['repeats'], fixed_source_move=work['sources.move'],
                  fixed_before_pose=work['calls.before_pose'],
                  checks={k:work[k] for k in ('stale','under','failed','fallback')})
    if all('coverage' in b for b in blocks):
        coverage = sum((b['coverage'] for b in blocks), Counter())
        require(coverage['frames']==updates and coverage['avatars']<=poses,
                'coverage outside successful pose count')
        peak = max(b['coverage']['peakSlabs'] for b in blocks)
        result.update(point_lights_per_update=mean(coverage['bulbs']),
                      face_requests_per_update=mean(coverage['requested']),
                      coverage={k:coverage[k] for k in ('bulbs','incomplete','requested','missing','dense','avatars')},
                      peak_slabs=peak, peak_backing_MiB=(8192**2+peak*2176**2)*24/2**20,
                      pose_calls_outside_request_set=poses-coverage['avatars'])
    return result


def read(log, virtual):
    lines = log.read_text(encoding='utf-8',errors='replace').splitlines()
    def matching(key):
        return [s for s in lines if key in s]
    require(matching('Goodbye!') and matching('current pose, all casters, grouped by lamp'), 'wrong run')
    arrival = stamp(matching('LLAgent::handleTeleportFinished :')[-1])
    quit_at = stamp(matching('LLAppViewer::requestQuit :')[-1])-arrival
    blocks = [dict(end=stamp(s)-arrival,work=sw.decode(s)) for s in matching(sw.TAG)]
    fps = [(stamp(s)-arrival,float(s.split('FPS: ')[1].split()[0]))
           for s in matching('display_stats : FPS: ')]
    if virtual:
        require(matching('vulkanstorm-virtual.exe') and matching('512 interior, atlas 32768, slots 976'),
                'virtual viewer not active')
        pages = matching('VirtualCoverageV1 ')
        samples = matching('WidePoseSampleV1 ')
        require(len(pages)==len(samples)==len(blocks)-1==20, 'unexpected block count')
        for b,p,s in zip(blocks[:-1],pages,samples,strict=True):
            require(stamp(p)==stamp(s)==arrival+b['end'], 'unaligned reports')
            c = fields(p,'VirtualCoverageV1 ','frames bulbs incomplete requested dense missing avatars peakSlabs')
            require(c['frames']==b['work']['frames']==64 and 6*c['bulbs']<=c['requested'], 'invalid block')
            b['coverage']=c
            b['wide']=fields(s,'WidePoseSampleV1 ','active deferred partial repairs incomplete')
        require(blocks[-2]['end']<quit_at<=blocks[-1]['end'] and blocks[-1]['work']['frames']==48,
                'unexpected shutdown tail')
    return blocks, fps, quit_at


def matched(blocks, fps, quit_at):
    # Exclude partial blocks, the first minute and the shutdown interval.
    require(quit_at>196, 'short session')
    inside = [b for a,b in zip(blocks,blocks[1:]) if 61<=a['end'] and b['end']<=196]
    rates = [f for t,f in fps if 61<=t<=196]
    return dict(**summarize(inside),reported_fps_median=median(rates),reported_fps_min=min(rates),
                first_block_start_s=blocks[blocks.index(inside[0])-1]['end'],last_block_end_s=inside[-1]['end'])


def review(virtual, receiver):
    blocks,rates,quit_at = read(virtual,True)
    prior = matched(*read(receiver,False))
    current = matched(blocks,rates,quit_at)
    full = blocks[:-1]
    require([b['end'] for b in full[10:13]+full[17:]]==[37,44,50,133,157,182], 'unexpected walk timeline')
    samples = sum((b['wide'] for b in full),Counter())
    return dict(spdx='GPL-3.0-or-later',date_utc='2026-12-19',
        scope='Anonymous log totals. Times relative to final teleport. No pixel or individual caster data.',
        quit_requested_s=quit_at,full=summarize(full),work_including_shutdown=summarize(blocks),
        wide_snapshots=dict(count=len(full),**{k:samples[k] for k in full[0]['wide']}),
        early_high_demand=summarize(full[10:13]),late_high_demand=summarize(full[17:]),
        matched_window=dict(seconds=[61,196],receiver=prior,virtual=current,
            pose_share_of_gpu_increase_pct=round(100*(current['gpu_ms']['pose']-prior['gpu_ms']['pose'])/
                                                  (current['total_gpu_ms']-prior['total_gpu_ms']),2)),
        blocks=[dict(end_s=b['end'],**summarize([b])) for b in blocks],
        reported_fps=[p for p in rates if p[0]<=quit_at],
        limits=['GPU timestamps include possible submission gaps. CPU and GPU intervals overlap.',
                'Wide projector counts sample the last update of each full block. Coverage drops the partial tail.',
                'Windows compare different walks and changing crowds. Timing blocks do not identify a location.',
                'Reported FPS divides recent displays by a nominal ten seconds even if the report is late.'])


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('virtual',type=Path)
    parser.add_argument('receiver',type=Path)
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    result=review(args.virtual,args.receiver)
    data=json.dumps(result,indent=2,allow_nan=False)+'\n'
    if args.record:
        TARGET.write_text(data,encoding='utf-8',newline='\n')
    require(TARGET.read_text(encoding='utf-8')==data,'walk evidence changed')
    print(result['full']['coverage'],result['wide_snapshots'],result['matched_window']['pose_share_of_gpu_increase_pct'])
