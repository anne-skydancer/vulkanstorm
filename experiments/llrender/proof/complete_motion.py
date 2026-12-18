# SPDX-License-Identifier: GPL-3.0-or-later
"""Check residual three-display brightness changes after same-pose comparison."""
import argparse
from hashlib import sha256
import json
from pathlib import Path

import numpy as np

from replay import require
import schedule_walk
from tilt import trace
import whole_events as ev
import whole_report as avatar
from whole_study import excursion, triplets


EVIDENCE = Path(__file__).resolve().parents[1]/'evidence'


def terminal(path,rows,frames,plan):
    # No shadow update does not imply a duplicate colour frame. Compare the
    # actual masks by pixel address, retaining only aggregate measures.
    before,after = rows[-2:]
    require(after['display']==len(plan) and before['display']==len(plan)-1,'missing tail geometry')
    need = sum(avatar.HEADER.size + 16*r['whole']['visible'] for r in (before,after))
    with path.open('rb') as stream:
        stream.seek(-need,2)
        a,b = [avatar.decode(stream.read(avatar.HEADER.size),stream) for _ in range(2)]
        require(not stream.read(1) and a.info['display']==before['display'] and
                b.info['display']==after['display'],'terminal geometry mismatch')
    left,right = np.argsort(a.pixels),np.argsort(b.pixels)
    same = (a.size==b.size and np.array_equal(a.pixels[left],b.pixels[right])
            and np.array_equal(a.flags[left],b.flags[right]))
    return dict(repeated_viewer_frame=before['frame']==after['frame'],same_camera=frames[-1]['same_camera'],
                same_layout=not frames[-1]['layout_change'],same_coverage=same,
                forward_unequal=int(np.count_nonzero(a.values[left,avatar.FORWARD]!=
                                                     b.values[right,avatar.FORWARD])) if same else None,
                updated=plan[-1]['mode']=='measure',paired=bool(after['whole']['paired']))


def summary(rows,key,frames,expected):
    # Retain exactly the original stable-mask gates and threshold.
    stable = triplets(rows,key)
    require(stable['eligible']==expected['eligible'] and stable['cuts']==expected['cuts'],
            'different triplet selection')
    by_id = {r['display']:r for r in rows}
    changes = []
    held = slow = 0
    for a,b,c in zip(rows,rows[1:],rows[2:]):
        if any(not t[key] or not t[key]['paired'] or t['skipped_lamps'] for t in (a,b,c)):
            continue
        if not (ev.gate(a,b,key) or ev.gate(b,c,key)):
            slow += 1
            held += int(b['clock']['held'] and c['clock']['held'])
    for item in stable['remaining']:
        d = item['display']
        r = [by_id[i] for i in (d-1,d,d+1)]
        post = [v[key]['post_opaque_mean'] for v in r]
        lamps = [v[key]['paired']['live_mean'] for v in r]
        require(item['live']==excursion(*post)==item['estimated'],'different live and redraw excursions')
        short = not (ev.gate(r[0],r[1],key) or ev.gate(r[1],r[2],key))
        changes.append(dict(display=d,elapsed_ms=frames[d-1]['elapsed_ms'],
                            post=post,compared_lamps=lamps,measured=[v['measured_lamps'] for v in r],
                            post_excursion=item['live'],lamp_excursion=excursion(*lamps),
                            residual_excursion=excursion(*(x-y for x,y in zip(post,lamps))),
                            slow_camera=short,held=bool(r[1]['clock']['held'] and r[2]['clock']['held']),
                            changed_layout=any(f['layout_change'] for f in frames[d-1:d+1]),
                            travel_m=round(sum(v['clock']['eye'] for v in r[1:]),6),
                            opaque_counts=[v[key]['opaque'] for v in r]))
    require(len(changes)==stable['cuts']['0.01']['live'],'wrong excursion count')
    return dict(stable_triplets=stable['eligible'],reversals=len(changes),
                held_triplets=held,held_reversals=sum(t['held'] for t in changes),
                slow_triplets=slow,slow_reversals=sum(t['slow_camera'] for t in changes),
                residual_at_cut=sum(t['residual_excursion']>=avatar.THRESHOLD for t in changes),
                lamp_at_cut=sum(t['lamp_excursion']>=avatar.THRESHOLD for t in changes),changes=changes)


def analyse(folder):
    expected = json.loads((EVIDENCE/'complete-walk.json').read_bytes())
    private = json.loads((folder/'whole/report.json').read_bytes())
    require(private['input_sha256']==expected['whole_sha256'] and
            expected['whole']['paired']['unequal_pixels']==0,'need matching exact pairs')
    packets = folder/'packets'
    def read(name):
        data = (packets/name).read_bytes()
        require(sha256(data).hexdigest()==expected[name.split('.')[0]+'_sha256'],'different '+name)
        return data
    angles = read('angles.bin')
    frames = list(trace(angles))
    schedule_walk.scene(frames,read('layouts.bin'))
    plan = schedule_walk.schedule(read('schedule.csv'),len(frames))
    raw = private['displays']
    end = terminal(packets/'whole.bin',raw,frames,plan)
    rows = [r for r in raw if plan[r['display']-1]['mode']=='measure']
    ev.join(rows,list(ev.clock_rows(angles)))
    require(len(rows)==expected['measurement']['displays'],'wrong display count')
    return dict(spdx='GPL-3.0-or-later',whole_sha256=private['input_sha256'],terminal=end,
                first_visible_ms=next(f['elapsed_ms'] for r,f in
                    ((r,frames[r['display']-1]) for r in raw) if r['whole']['visible']),
                peak_dynamic_faces=max(e['faces'] for e in plan),
                whole=summary(rows,'whole',frames,expected['whole']['stable_mask_triplets']),
                back=summary(rows,'torso',frames,expected['back_projection']['stable_mask_triplets']),
                limits=['Held requires matching camera matrices and viewport on both steps. Slow allows '
                        'up to 0.25 m translation and 10 degrees angular change per step. '
                        'Visible surfaces, animation and occlusion can still change.',
                        'Lamp sums include eligible compared lamps only. Subtracting these from post-light '
                        'mean luminance is a diagnostic. It cannot identify a lamp or establish a defect.',
                        'The last display without an update remains unverified even for equal masks.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    result = analyse(args.folder)
    target = EVIDENCE/'complete-motion.json'
    if args.record:
        target.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    require(json.loads(target.read_bytes())==result,'different motion evidence')
    print(result['terminal'])
    for k in ('whole','back'):
        print(k,{name:v for name,v in result[k].items() if name!='changes'})
