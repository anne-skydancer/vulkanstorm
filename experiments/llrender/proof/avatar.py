# SPDX-License-Identifier: GPL-3.0-or-later
"""Launch one manual-login study or analyse its frame-aligned, local-only samples."""
import argparse
import collections
import csv
import json
import math
from pathlib import Path
import time

from observe import AVATAR, EXPERIMENT, OUT, REPO, file_hash, launch, world_vertex_digest
from light_layouts import summarise
from qualify import check_floor_build
from tilt import trace

SITES = ('chest', 'pelvis', 'knee', 'control')
EVIDENCE = Path(__file__).resolve().parents[1] / 'evidence/avatar-packed.json'


def check():
    expected = json.loads(EVIDENCE.read_bytes())
    shaders = world_vertex_digest()
    check_floor_build(file_hash(EXPERIMENT), shaders)
    utility = Path('app_settings/shaders/class1/deferred/shadowStochasticUtil.glsl')
    subject = file_hash(AVATAR.parent / utility)
    if subject != file_hash(REPO / 'indra/newview' / utility) or subject != expected['filter_sha256']:
        raise ValueError('Stochastic filter differs from tested source or stage')
    binary = file_hash(AVATAR)
    if binary != expected['diagnostic_sha256']:
        raise ValueError('Unqualified avatar executable')
    print('Verified', AVATAR, binary, 'world shaders', shaders, flush=True)
    return dict(binary_sha256=binary, world_vertex_sha256=shaders, filter_sha256=subject)


def analyse(rows, frames):
    # Display is a one-based index into angles.bin. A frame counter, rather than
    # a wall-clock match, joins the update and the main light pass in the viewer.
    coverage = collections.Counter()
    groups = collections.Counter()
    peaks = collections.defaultdict(float)
    events = []
    previous = 0
    used = set()
    for r in rows:
        display, frame, lamp = (int(r[k]) for k in ('display', 'frame', 'lamp'))
        if not (previous <= display <= len(frames) and display > 0):
            raise ValueError('Out-of-order or unpaired display')
        if previous != display:
            used.clear()
            previous = display
            coverage['displays'] += 1
            coverage['ready'] += int(r['ready'])
            coverage['cap_displays'] += int(int(r['cap_skips']) > 0)
        if lamp in used:
            raise ValueError('Duplicate lamp on one display')
        used.add(lamp)
        if not lamp:
            continue
        coverage['tested_faces'] += 1
        coverage['submitted_faces'] += int(r['consumed'])
        if int(r['age']) > 0:
            coverage['stale_candidates'] += 1
            coverage['stale_measured'] += int(r['measured'])
        if r['measured'] != '1':
            continue
        f = frames[display-1]
        age, cause = int(r['age']), r['cause']
        if (f['local_mode'] != 'pool' or r['consumed'] != '1' or r['ready'] != '1' or
                (age == 0) != (cause == 'current') or age < 0):
            raise ValueError('Inconsistent comparison')
        coverage['measured_faces'] += 1
        solo = r['previous'] == r['current'] == '1'
        group = ('solo_' if solo else 'mixed_or_unknown_') + cause
        groups[group] += 1
        delta = {}
        mask = int(r.get('sites', '15'))  # first-generation captures required all four
        if not (9 <= mask <= 15):
            raise ValueError('Missing control or all avatar sites')
        for index, site in enumerate(SITES):
            if not (mask & (1 << index)):
                if any(r[c+'_'+site] for c in ('pre','post','live','fresh','static')):
                    raise ValueError('Value supplied for absent site')
                continue
            coverage['measured_'+site] += 1
            pre, post, live, fresh, static = (float(r[c+'_'+site]) for c in ('pre','post','live','fresh','static'))
            if not all(map(math.isfinite, (pre, post, live, fresh, static))):
                raise ValueError('Non-finite light sample')
            delta[site] = fresh-live
            peaks[group+'_'+site] = max(peaks[group+'_'+site], abs(delta[site]))
        site = max((k for k in SITES[:3] if k in delta), key=lambda k: abs(delta[k]))
        # Keep the largest single-face effects for inspection. This is a ranking,
        # not a visibility threshold and not a verdict about the recorded video.
        if delta[site]:
            events.append(dict(display=display, frame=frame, lamp=lamp, face=int(r['face']),
                               point=bool(int(r['point'])), age=age, group=group, site=site,
                               move_m=float(r['move_m']), delta=delta[site], control=delta['control'],
                               **{c:float(r[c+'_'+site]) for c in ('pre','post','live','fresh','static')}))
            if len(events) >= 512:
                events = strongest(events)
    if not coverage['measured_faces']:
        raise ValueError(f'No paired lamp samples. Raw capture retained. Coverage {dict(coverage)}')
    return dict(coverage=dict(coverage), groups=dict(groups), max_abs_delta=dict(peaks), events=strongest(events))


def strongest(events):
    # Preserve controls and alternative explanations even if other groups dominate.
    selected = []
    for group in sorted({e['group'] for e in events}):
        found = (e for e in events if e['group'] == group)
        selected.extend(sorted(found, key=lambda e: abs(e['delta']), reverse=True)[:12])
    return selected


def review(folder):
    packets = folder / 'packets'
    session = json.loads((folder/'session.json').read_bytes())
    expected = json.loads(EVIDENCE.read_bytes())
    packed = session['binary_sha256'] == expected['diagnostic_sha256']
    if not packed:
        expected = json.loads(EVIDENCE.with_name('avatar.json').read_bytes())
    if (session['binary_sha256'] != expected['diagnostic_sha256'] or
            session['filter_sha256'] != expected['filter_sha256'] or
            session['world_vertex_sha256'] != expected['world_vertex_sha256']):
        raise ValueError('Capture identity differs from avatar evidence')
    fields = ('local_mode','utc_ms','start_steady_ms','end_steady_ms','spot_tiles','point_tiles')
    frames = [{k:f[k] for k in fields} for f in trace((packets/'angles.bin').read_bytes())]
    if packed:
        layout = summarise((packets/'layouts.bin').read_bytes(), frames)
        (folder/'layouts.json').write_text(json.dumps(layout, indent=2)+'\n')
    with (packets/'avatar.csv').open(newline='', encoding='ascii') as stream:
        result = analyse(csv.DictReader(stream), frames)
    result['input_sha256'] = {name:file_hash(packets/name) for name in ('angles.bin', 'avatar.csv')}
    if packed:
        result['input_sha256']['layouts.bin'] = file_hash(packets/'layouts.bin')
        result['layout_counts'] = layout['counts']
    (folder/'comparison.json').write_text(json.dumps(result, indent=2)+'\n')
    print(folder, result['coverage'], result['groups'], flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--check-only', action='store_true')
    mode.add_argument('--analyse', type=Path)
    mode.add_argument('--launch', action='store_true')
    args = parser.parse_args()
    if args.analyse:
        review(args.analyse)
        return
    info = check()
    if not args.launch:
        return
    dest = OUT / time.strftime('%Y%m%d-%H%M%S-avatar')
    dest.mkdir(parents=True)
    proc, flags = launch(AVATAR, dest/'private', world=True, recording=dest/'packets', avatar=True)
    info.update(pid=proc.pid, args=flags, capture='avatar')
    (dest/'session.json').write_text(json.dumps(info, indent=2)+'\n')
    print('Capturing after manual sign-in.', dest, flush=True)
    code = proc.wait()
    if code:
        raise RuntimeError(f'Viewer exited with {code}. Raw files retained at {dest}')
    review(dest)


if __name__ == '__main__':
    main()
