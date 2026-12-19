# SPDX-License-Identifier: GPL-3.0-or-later
"""GL-free lamp pool controls. --private replays the four world-suite layout hashes."""
import argparse
from collections import Counter
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import tempfile

from light_layouts import layouts
from replay import require, sha
from venue_layouts import geometry

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
TMP = REPO / '.fixture-tmp/m01'
OUT = HERE.parent / 'evidence/lamp-pool.json'
WORLD = OUT.with_name('world-suite.json')
SOURCES = ('core/lamp_pool.h', 'core/lamp_plan.h', 'core/view_family.h', 'core/frame_plan.h',
           'core/presentation.h', 'core/resources.h', 'proof/lamp_pool_test.cpp', 'proof/lamp_pool.py',
           'proof/light_layouts.py', 'proof/venue_layouts.py', 'proof/tilt.py', 'proof/replay.py')
FIELDS = ('displays', 'pressure_displays', 'same_display_reuses', 'slot_identity_changes',
          'redrawn_lamps', 'redrawn_faces')
ROW = struct.Struct('<IIIff')
CAPACITIES = (32, 64, 128, 192, 256, 288, 320)


def recordings():
    wanted = json.loads(WORLD.read_bytes())['private_layouts']['sha256']
    require(len(wanted) == 4, 'Expected four private M1LT hashes')
    seen = set()
    for path in sorted((REPO/'reports/llrender/observations').rglob('layouts.bin')):
        raw = path.read_bytes()
        key = sha(raw)
        if key in wanted and key not in seen:
            yield key, raw, wanted[key]
            seen.add(key)
    require(len(seen) == len(wanted), 'Missing M1LT recordings from world-suite.json')


def capacity(counts):
    values = sorted(counts)
    return {f'p{q}': values[math.ceil(q*len(values)/100)-1] for q in (50, 95, 99, 100)}


def prepare(raw, expected, target):
    # Keep first submission order. Record IDs persist while allocated.
    # Never infer a clean return from an earlier display after a gap.
    counts = []
    prior = {}
    observed = complete = cold = cold_faces = 0
    with target.open('wb') as stream:
        for display, _, _, lamps in layouts(raw):
            counts.append(len(lamps))
            stream.write(struct.pack('<I', len(lamps)))
            current = {}
            for key, (fov, aspect, sizes) in lamps.items():
                point, token = key
                _, faces = geometry(point, fov, aspect)
                require(sizes.keys() <= faces.keys(), 'Unknown projection face')
                mask = sum(1 << face for face in faces)
                generation, previous = prior.get(key, (display, None))
                aperture = (fov, aspect, mask)
                if previous != aperture:
                    cold += 1
                    cold_faces += len(faces)
                current[key] = (generation, aperture)
                stream.write(ROW.pack(2*token+point, generation, mask, fov, aspect))
                observed += len(sizes)
                complete += len(faces)
            prior = current
    for field, value in (('displays', len(counts)), ('lamp_submissions', sum(counts)),
                         ('observed_faces', observed), ('complete_faces', complete)):
        require(value == expected[field], f'World replay mismatch in {field}')
    return counts, dict(displays=len(counts), lamp_submissions=sum(counts), complete_faces=complete,
                        new_or_changed_lamps=cold, new_or_changed_faces=cold_faces)


def private(exe, work):
    source = {}
    totals = Counter()
    sizes = []
    tests = {(c, w): Counter() for c in CAPACITIES for w in (1, 8)}
    target = work/'demands.bin'
    for key, raw, expected in recordings():
        counts, stats = prepare(raw, expected, target)
        source[key] = dict(stats, lamps_per_display=capacity(counts))
        sizes.extend(counts)
        totals.update(stats)
        for (c, w), result in tests.items():
            row = subprocess.check_output([exe, target, str(c), str(w)], cwd=work, text=True, timeout=180)
            data = dict(zip(FIELDS, map(int, row.split()), strict=True))
            require(data['displays'] == len(counts) and data['pressure_displays'] == sum(n > c for n in counts)
                    and data['same_display_reuses'] == sum(max(0, n-c) for n in counts), 'Wrong slot budget')
            for name in ('lamps', 'faces'):
                floor = stats['new_or_changed_'+name]
                require(data['redrawn_'+name] >= floor and (max(counts) > c or data['redrawn_'+name] == floor),
                        'Incorrect residency for an unchanged layout')
            result.update(data)
        print('M1LT', key[:8], len(counts), 'displays, peak', max(counts), flush=True)
    rows = []
    for (c, w), result in tests.items():
        rows.append(dict(slots=c, spill_width=w, fixed_depth_bytes=c*6*544**2*4, **result,
                         clean_lamps=totals['lamp_submissions']-result['redrawn_lamps'],
                         extra_redrawn_faces=result['redrawn_faces']-totals['new_or_changed_faces']))
    return dict(sha256=dict(sorted(source.items())), totals=dict(totals), lamps_per_display=capacity(sizes),
                policies=rows, scope=[
                    'M1LT submitted lamps in first appearance order per display. Counts omit lamps with no submitted face.',
                    'Pool IDs persist while allocated. Re-entry after a gap, first use and aperture changes force a full redraw.',
                    'Static caster and transform revisions are assumed. The stream cannot measure true cache hits or frame time.',
                    'One fixed slot reserves six guarded 544x544 D32F faces with 512x512 interiors. Other GPU storage excluded.',
                    'Slot identity changes count overwrites of a different lamp. Same-display reuses require prior consumption.',
                    'Percentiles use nearest rank over all displays, including empty ones. Counts aggregate four independent runs.'
                ])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--record', action='store_true', help='Record both host tests and private replay')
    mode.add_argument('--verify', action='store_true', help='Compare the selected controls to the receipt')
    parser.add_argument('--private', action='store_true', help='Find recordings by their world-suite SHA-256 hashes')
    args = parser.parse_args()
    TMP.mkdir(parents=True, exist_ok=True)
    os.environ['TEMP'] = os.environ['TMP'] = os.environ['TMPDIR'] = str(TMP)
    hashes = {p: sha((HERE.parent/p).read_bytes().replace(b'\r\n', b'\n')) for p in SOURCES}
    with tempfile.TemporaryDirectory(dir=TMP, prefix='lamp-pool-') as name:
        work = Path(name)
        exe = work / ('lamp_pool.exe' if os.name == 'nt' else 'lamp_pool')
        subprocess.run(['g++', '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
                        HERE/'lamp_pool_test.cpp', '-o', exe], cwd=work, check=True)
        controls = subprocess.check_output([exe], cwd=work, text=True, timeout=60).strip()
        print(controls, flush=True)
        result = dict(spdx='GPL-3.0-or-later', source_sha256_lf=hashes, controls=controls)
        if args.record or args.private:
            result['private_layouts'] = private(exe, work)
    if args.record:
        OUT.write_text(json.dumps(result, indent=2, allow_nan=False)+'\n', encoding='utf-8', newline='\n')
    if args.verify:
        prior = json.loads(OUT.read_bytes())
        if not args.private:
            prior.pop('private_layouts')
        require(result == prior, 'Lamp pool evidence differs')
        print('PASS lamp pool evidence')


if __name__ == '__main__':
    main()
