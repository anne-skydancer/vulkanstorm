# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify aggregate local caster preparation and lamp submissions in a closed M5 log."""
import argparse
from collections import Counter
from datetime import datetime
import hashlib
import json
from pathlib import Path
import re

import live_records
import m5_viewer as viewer

EVIDENCE = Path(__file__).resolve().parents[1]/'evidence'
STAGES = {'M5Appearance': 'm5-appearance', 'M5SunLive': 'm5-sun-live', 'M5Fit': 'm5-fit',
          'M5Texture': 'm5-texture', 'M5Transparent': 'm5-transparent', 'M5Owned': 'm5-owned', 'M5Shared': 'm5-shared',
          'M5Batches': 'm5-batches', 'M5Opaque': 'm5-opaque'}
MASKS = ('visibleMask', 'classicMask', 'substituteMask')
COVERAGE = ('transparentMask', 'unverifiedMask')
OWN = ('self', *MASKS, 'wornFaces', 'hiddenFaces', 'unfittedFaces', 'emptySelf', 'fitted', 'fittedTriangles')
DRAW = ('lights', 'faces', 'ownFaces', 'submitted', 'pixels', 'misses')
FIELDS = ('frames', *OWN, *DRAW)
MARKER = b'ProxyCasterV1 '


def require(condition, message):
    if not condition:
        raise ValueError(message)


def session(log, stage):
    # Each stage uses the same executable name. Check the directory of the
    # loaded runtime as well as the current receipt and binary on disk.
    paths = re.findall(rb'[\\/](M5\w+)[\\/]RelWithDebInfo[\\/](app_settings|skins)\b', log)
    require({s for s, _ in paths} == {stage.encode()} and viewer.EXE.name.encode() in log,
            'wrong or ambiguous viewer stage')
    markers = [b'M5 device ready ', b'--> STATE_STARTED', b'M5 device closed ', b'Goodbye!']
    require(all(log.count(m) == 1 for m in markers) and
            all(log.index(a) < log.index(b) for a, b in zip(markers, markers[1:])),
            'one signed-in session and normal shutdown required')
    require(b'M5 record fixture' not in log and
            b'ProxyCasterV1 ready 512x512 samples=8 reads=4' in log, 'missing caster configuration')
    started = next(line[:20] for line in log.splitlines() if markers[0] in line)
    return datetime.strptime(started.decode('ascii'), '%Y-%m-%dT%H:%M:%S%z')


def receipt(stage, started):
    binary = viewer.BUILD/'newview'/stage/'RelWithDebInfo'/viewer.EXE.name
    recorded = json.loads((EVIDENCE/(STAGES[stage]+'-viewer.json')).read_bytes())
    digest = viewer.digest(binary)
    require(binary.stat().st_mtime < started.timestamp()+1, 'staged binary postdates the session')
    require(digest == recorded['binary_sha256'] == recorded['records_probe']['binary_sha256'],
            'staged viewer and signed-out receipt disagree')
    require(bool(recorded['records_probe']['sun'].get('whole_draw_fixture')) == (stage != 'M5Appearance'),
            'viewer receipt belongs to a different stage')
    return digest


def block(line, coverage=False):
    # Whitelist the integer counters. Ignore the timing floats and anything
    # else in the viewer log. Never repeat a source line in an error.
    fields = {}
    for token in line.split():
        name, _, value = token.partition(b'=')
        key = name.decode('ascii', 'replace')
        if key in FIELDS or (coverage and key in COVERAGE):
            require(key not in fields and value.isdigit() and len(value) <= 20,
                    'duplicate or invalid proxy counter')
            fields[key] = int(value)
    require(all(k in fields for k in FIELDS) and fields['frames'] == 64, 'incomplete proxy block')
    b = fields
    if coverage:
        require(all(k in b and b[k] <= 0xff for k in COVERAGE) and
                not (b['unverifiedMask'] & ~b['visibleMask']) and
                (b['self'] or not b['transparentMask']), 'invalid alpha publication masks')
    require(b['emptySelf'] <= b['self'] <= 64, 'invalid wearer count')
    # Masks are ORed over the block. The same section can legitimately
    # appear in both fitted and substitute masks on different displays.
    require(b['visibleMask'] <= 0xff and
            not ((b['classicMask'] | b['substituteMask']) & ~b['visibleMask']) and
            not (b['substituteMask'] & ~0x1a), 'invalid mesh visibility or substitute')
    prepared = b['self'] - b['emptySelf']
    classics = b['fitted'] - b['wornFaces']
    require(0 <= classics <= prepared and bool(classics) == bool(b['classicMask']) and
            bool(b['fitted']) == bool(b['fittedTriangles']), 'inconsistent fitted counts')
    require((b['self'] or not any(b[k] for k in OWN)) and
            (prepared or not (b['fitted'] or b['substituteMask'] or b['ownFaces'])),
            'geometry attributed to an absent wearer')
    require(b['ownFaces'] <= b['faces'] and b['lights'] <= b['faces'] <= 6*b['lights'] and
            bool(b['faces']) == bool(b['submitted']) and b['submitted'] >= b['faces'],
            'inconsistent lamp submissions')
    return {k: b[k] for k in (FIELDS + COVERAGE if coverage else FIELDS)}


def summarize(log, coverage=False):
    rows = [block(line.partition(MARKER)[2], coverage) for line in log.splitlines()
            if MARKER in line and not line.partition(MARKER)[2].startswith(b'ready ')]
    require(rows, 'no complete 64-update proxy blocks')
    # A full block can contain several outfits or poses. An identical
    # aggregate in adjacent blocks is evidence of repeatability only.
    masks = MASKS + COVERAGE if coverage else MASKS
    columns = OWN + COVERAGE if coverage else OWN
    keys = [tuple(b[k] for k in columns) if b['self'] == 64 and not b['emptySelf'] else None for b in rows]
    counts = Counter(k for k in keys if k)
    repeated = {a for a, b in zip(keys, keys[1:]) if a and a == b}
    dominant = max((k for k in counts if k in repeated), key=counts.get, default=None)
    stable = None
    if dominant:
        first = next(i for i, (a, b) in enumerate(zip(keys, keys[1:])) if a == b == dominant)
        stable = dict(matching_blocks=counts[dominant], first_repeated_block=first+1,
                      leading_blocks=first, masks={k: rows[first][k] for k in masks},
                      per_update={k: rows[first][k]/64 for k in OWN if k not in MASKS})
    totals = {k: sum(b[k] for b in rows) for k in ('frames', *OWN, *DRAW) if k not in MASKS}
    return dict(blocks=len(rows), totals=totals, masks_within_visible=True,
                blocks_with_classic=sum(bool(b['classicMask']) for b in rows),
                blocks_with_substitute=sum(bool(b['substituteMask']) for b in rows),
                blocks_without_self=sum(not b['self'] for b in rows),
                partial_self_blocks=sum(0 < b['self'] < 64 for b in rows),
                blocks_with_empty_self=sum(b['emptySelf'] > 0 for b in rows),
                blocks_with_own_faces=sum(b['ownFaces'] > 0 for b in rows),
                blocks_with_submissions=sum(b['submitted'] > 0 for b in rows),
                wearer_prepared=totals['self'] > totals['emptySelf'],
                wearer_submitted=bool(totals['ownFaces']), any_submissions=bool(totals['submitted']),
                first_block=rows[0], dominant=stable, last_five=rows[-5:])


def analyze(log, stage, expected=None):
    digest = hashlib.sha256(log).hexdigest()
    require(not expected or expected.lower() == digest, 'viewer log checksum mismatch')
    started = session(log, stage)
    binary = receipt(stage, started)
    live = stage != 'M5Appearance'
    result = live_records.validate_live(log) if live else live_records.validate_sun(log, parity=True)
    sun = result['sun']
    world = log.split(b'--> STATE_STARTED', 1)[1].split(b'M5 device closed ', 1)[0]
    metrics = b'\n'.join(line for line in world.splitlines()
                         if b'#ProjectorShadows#' in line and b'llproxy::Pass::prepare : ' in line)
    return dict(spdx='GPL-3.0-or-later', stage=stage, device_ready_utc=started.isoformat(),
                log_sha256=digest, binary_sha256=binary,
                provenance='The log identifies the runtime directory. The hash verifies the staged executable against the viewer receipt. The log does not attest the running image hash.',
                scope='Complete 64-update blocks logged after sign-in. Masks are unions. Repeated wearer counts describe loading and stability indirectly. Lamp counters cover all casters except ownFaces. Submission cannot establish visible shadow coverage or quality.',
                sun_parity={k: sun[k] for k in ('compared','covered','mask','different','pixels','xyz_checked','xyz_different')},
                record_faults=result['records']['faults'], proxy=summarize(metrics, live),
                **({'live_sun': result['live']} if live else {}))


def self_test():
    def row(**changes):
        fields = dict.fromkeys(FIELDS, 0)
        fields.update(frames=64, self=64, visibleMask=0x1a, classicMask=2,
                      substituteMask=0x18, wornFaces=128, fitted=192, fittedTriangles=640)
        fields.update(changes)
        return MARKER + ' '.join(f'{k}={v}' for k,v in fields.items()).encode() + b' private=123\n'
    cold = row(wornFaces=64, fitted=128, unfittedFaces=96)
    crowd = row(lights=1, faces=2, submitted=120)
    own = row(lights=1, faces=2, ownFaces=1, submitted=180)
    measured = summarize(cold + row()*4 + crowd + own)
    require(measured['dominant']['leading_blocks'] == 1 and measured['dominant']['matching_blocks'] == 6 and
            len(measured['last_five']) == 5 and measured['blocks_with_own_faces'] == 1 and
            measured['blocks_with_submissions'] == 2 and 'private' not in json.dumps(measured),
            'aggregate regression')
    require(not summarize(row())['any_submissions'] and not summarize(crowd)['wearer_submitted'] and
            not summarize(cold+row())['dominant'], 'unobserved state inferred')
    require(summarize(row(classicMask=0x1a))['wearer_prepared'], 'mixed mask incorrectly rejected')
    published = row(transparentMask=1, unverifiedMask=2)
    require(summarize(published*2, True)['dominant']['masks']['transparentMask'] == 1, 'hair evidence lost')
    for bad in (row(), row(transparentMask=1, unverifiedMask=1), row(transparentMask=256, unverifiedMask=0)):
        try:
            summarize(bad, True)
        except ValueError:
            continue
        raise AssertionError('missing or contradictory alpha status accepted')
    empty = row(visibleMask=0, classicMask=0, substituteMask=0, fitted=0, fittedTriangles=0,
                wornFaces=0, emptySelf=64)
    require(not summarize(empty)['wearer_prepared'], 'empty avatar became a caster')
    for bad in (b'', row(frames=63), row().replace(b' self=64', b''), row(visibleMask=2),
                row(visibleMask=0xff, substituteMask=1), row(emptySelf=65), row(ownFaces=1),
                row(fitted=1), row(self=0), row().strip()+b' self=64', row(hiddenFaces=-1)):
        try:
            summarize(bad)
        except ValueError:
            continue
        raise AssertionError('invalid block accepted')
    fixture = (b'/M5Appearance/RelWithDebInfo/app_settings/ '+viewer.EXE.name.encode()+
               b'\n2026-01-02T03:04:05Z M5 device ready ok\nProxyCasterV1 ready 512x512 samples=8 reads=4\n'
               b'--> STATE_STARTED\nM5 device closed ok\nGoodbye!')
    session(fixture, 'M5Appearance')
    for bad in (fixture.replace(b'M5Appearance', b'M5SunLive'), fixture.replace(b'STATE_STARTED', b''),
                fixture.replace(b'Goodbye!', b''), fixture+fixture):
        try:
            session(bad, 'M5Appearance')
        except ValueError:
            continue
        raise AssertionError('wrong stage or session accepted')
    print('PASS proxy appearance, loading, masks, lamp submission and invalid blocks')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--self-test', action='store_true')
    parser.add_argument('--world', type=Path)
    parser.add_argument('--stage', choices=STAGES)
    parser.add_argument('--sha256', help='Expected SHA-256 of the completed log')
    parser.add_argument('--record', action='store_true', help='Write the corresponding public aggregate')
    args = parser.parse_args()
    if args.self_test:
        self_test()
        return
    if not args.world or not args.stage:
        parser.error('--world and --stage are required')
    result = analyze(args.world.read_bytes(), args.stage, args.sha256)
    text = json.dumps(result, indent=2, allow_nan=False)+'\n'
    if args.record:
        name = STAGES[args.stage] + ('-world' if args.stage == 'M5Appearance' else '-appearance-world')
        (EVIDENCE/(name+'.json')).write_bytes(text.encode('ascii'))
    print(text, end='')


if __name__ == '__main__':
    main()
