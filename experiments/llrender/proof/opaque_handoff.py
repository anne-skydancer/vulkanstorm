# SPDX-License-Identifier: GPL-3.0-or-later
"""Reconcile main G-buffer submissions, shared geometry and the existing M5 world checks."""
import argparse
import hashlib
import json
from pathlib import Path
import re

import batch_handoff as batch
import live_records
import m5_viewer as m
import proxy_appearance
import shared_handoff as shared
import texture_handoff
import transparent_handoff as transparent

STAGE = 'M5Opaque'
FAMILIES = ('simple', 'mask', 'pbr', 'material', 'bump')
FIELDS = ('frames', 'rejected', 'attempts', 'issued', 'fallback', *FAMILIES,
          'rigged', 'animated', 'wide', 'pages', 'relocated', 'indices',
          'checks', 'different', 'targets', 'colors', 'invalid')


def parse(log):
    rows = re.findall(rb'M5 opaque closed\b([^\r\n]*)', log)
    m.require(len(rows) == 1, 'missing or repeated opaque close')
    fields = rows[0].split()
    m.require(len(fields) == len(FIELDS) and
              all(re.fullmatch(key.encode()+rb'=[0-9]{1,20}', field)
                  for key, field in zip(FIELDS, fields)), 'malformed opaque receipt')
    r = {key: int(field.split(b'=')[1]) for key, field in zip(FIELDS, fields)}
    m.require(max(r.values()) < 1 << 64, 'opaque counter overflow')
    m.require(not r['rejected'] and 0 < r['targets'] <= r['frames'] and r['colors'] in (3, 4),
              'missing or rejected G-buffer target')
    # Only plain alpha masks have a separate counter. PBR and material
    # masks stay with their respective families. Rigging is independent.
    n = r['issued']
    m.require(not r['invalid'] and n == sum(r[k] for k in FAMILIES) > 0 and n+r['fallback'] == r['attempts'],
              'unreconciled opaque draw ownership')
    m.require(max(r['rigged'], r['animated'], r['wide']) <= n and r['relocated'] <= r['pages'] <= n
              and 3*n <= r['indices'] <= 0x7fffffff*n and not r['indices'] % 3,
              'invalid opaque geometry totals')
    m.require(0 < r['checks'] <= n and not r['different'], 'missing or different opaque bindings')
    return r


def reconcile(log, opaque, geometry):
    alpha = geometry['rigid'] + geometry['rigged']
    arena = batch.reconcile(log, alpha + opaque['issued'])
    # Only alpha contributes to grouped commands. The separate untextured
    # runs have their own counters. Relocations must stay with their owner.
    pages = arena['draws'] - opaque['pages']
    moved = arena['relocated'] - opaque['relocated']
    m.require(0 < moved <= pages <= alpha and arena['grouped'] <= pages,
              'opaque and transparent arena draws do not reconcile')
    return arena


def comparison(log, opaque):
    rows = re.findall(rb'M5 paired G-buffer draws=(\d+) families=(\d+) rigged=(\d+) '
                      rb'colors=(\d+) packed=([01]) covered=(\d+) different=(\d+)', log)
    m.require(len(rows) == 3 == log.count(b'M5 paired G-buffer'), 'missing paired deferred displays')
    pairs = []
    for row in rows:
        draws, mask, rigged, colors, packed, covered, different = map(int, row)
        m.require(0 <= rigged <= draws <= opaque['issued'] and 0 < mask <= 31 and
                  0 < covered <= 320*180 and not different and colors == opaque['colors'],
                  'different or empty paired deferred display')
        pairs.append(dict(draws=draws, families=mask, rigged=rigged, colors=colors,
                          packed_depth_stencil=bool(packed), covered=covered, different=different))
    return pairs


def first_appearance(log):
    rows = re.findall(rb'M5 first mesh self=([01]) meshes=(\d+) targets=(\d+),(\d+),(\d+),(\d+) '
                      rb'waiting=(\d+) lower=(\d+) failed=(\d+) expired=([01]) '
                      rb'promotions=(\d+) held=(\d+)', log)
    m.require(rows and len(rows) == log.count(b'M5 first mesh'), 'missing first appearance')
    totals = dict(avatars=len(rows), self=0, meshes=0, targets=[0]*4, failed=0, promotions=0, held=0)
    for row in rows:
        own, count, *rest = map(int, row)
        levels = rest[:4]
        waiting, lower, failed, expired, promotions, held = rest[4:]
        m.require(not (waiting or lower or expired) and count == sum(levels),
                  'incomplete first appearance or expired wait')
        totals['self'] += own
        totals['meshes'] += count
        totals['targets'] = [a+b for a, b in zip(totals['targets'], levels)]
        totals['failed'] += failed
        totals['promotions'] += promotions
        totals['held'] += held
    m.require(totals['self'] == 1, 'self first presentation missing or repeated')
    return totals


def analyze(log, city):
    opaque = parse(log)
    m.require(not any(k in log for k in (b'M5 device failure', b'GL_INVALID_OPERATION',
                  b'GL_INVALID_VALUE', b'GL_INVALID_ENUM', b'GL_OUT_OF_MEMORY',
                  b'GL_INVALID_FRAMEBUFFER_OPERATION', b'GL_CONTEXT_LOST')), 'driver error')
    appearance = None
    if city:
        # A retained layout can be valid in either session. Cross-check
        # the full volume line and both paths before returning a report.
        draws = live_records.closed_totals(log, 'volume').get('draws', 0)
        report = shared.supplemental(log, STAGE, opaque=opaque, arena_draws=draws)
        arena = reconcile(log, opaque, report['geometry'])
        m.require(arena['mdi'] > 0, 'no multi-draw submission in extended coverage run')
        report['scope'] = ('Supplemental G-buffer and alpha coverage. '
                           'Full four-cascade coverage is checked in the home run.')
    else:
        result = live_records.validate_live(log)
        handoff = texture_handoff.parse(log, result['textures'], True)
        geometry = transparent.parse(log, handoff)
        arena = reconcile(log, opaque, geometry)
        ledger, state = shared.parse(log, geometry, arena['draws'], opaque=opaque)
        appearance = proxy_appearance.analyze(log, STAGE, hashlib.sha256(log).hexdigest())
        report = dict(spdx='GPL-3.0-or-later', binary_sha256=appearance['binary_sha256'],
                      log_sha256=appearance['log_sha256'], handoff=handoff, geometry=geometry,
                      shared=ledger, state=state, **result,
                      scope='Main opaque and stochastic geometry with sampled GL bindings. '
                            'These counts cannot establish G-buffer pixel parity.')
    report.update(opaque=opaque, arena=arena, paired=comparison(log, opaque),
                  first_appearance=first_appearance(log))
    report['paired_scope'] = ('Three 320x180 replays of migrated draws with the same live shaders and state. '
                              'Excludes unmigrated draws. First appearance counts only avatars that reached reveal.')
    return report, appearance


def offline():
    line = (b'M5 opaque closed frames=5 rejected=0 attempts=10 issued=9 fallback=1 simple=1 mask=1 '
            b'pbr=3 material=2 bump=2 rigged=2 animated=1 wide=1 pages=8 relocated=6 indices=48 '
            b'checks=4 different=0 targets=3 colors=4 invalid=0\r\n')
    r = parse(line)
    sample = (b'M5 paired G-buffer draws=4 families=23 rigged=1 colors=4 packed=1 covered=22 different=0\n')
    first = (b'M5 first mesh self=1 meshes=3 targets=0,1,1,1 waiting=0 lower=0 failed=0 '
             b'expired=0 promotions=1 held=2\n')
    comparison(sample*3, r)
    first_appearance(first)
    for check, bad in ((lambda s: comparison(s, r), [sample*2, sample.replace(b'different=0', b'different=1')*3,
                                                     sample.replace(b'covered=22', b'covered=0')*3]),
                       (first_appearance, [first*2, first.replace(b'expired=0', b'expired=1'),
                                           first.replace(b'lower=0', b'lower=1'), first.replace(b'meshes=3', b'meshes=4')])):
        for value in bad:
            try:
                check(value)
            except RuntimeError:
                continue
            raise AssertionError('malformed first mesh or paired replay accepted')
    parse(line.replace(b'colors=4', b'colors=3').replace(b'simple=1 mask=1', b'simple=2 mask=0'))
    cases = [b'', line+line, line+b'M5 opaque closed\n', line[:-4], line.strip()+b' other=3',
             line.replace(b'wide=1', b'pages=1'),
             line.replace(b'mask=1', b'mask=-1'), line.replace(b'frames=5', b'frames=18446744073709551616')]
    for key in FIELDS:
        value = 0 if key in ('frames', 'attempts', 'issued', 'checks', 'targets', 'colors') else 101
        cases.append(re.sub(rb'\b'+key.encode()+rb'=[0-9]+', f'{key}={value}'.encode(), line))

    geometry = dict(rigid=3, rigged=3, **{p+'_'+k: 1 for p in transparent.PASSES for k in ('rigid', 'rigged')})
    ledger = (b'M5 alpha shared closed supplied=3 bytes=300 failed=0 arrays=2 binds=4 hits=11 clears=2 '
              b'released=1 stale=0 immutable=10 issued=15 declined=0 checks=10 different=0 uploads=1 '
              b'reused=2 palette_bytes=96 busy=0 full=0\nM5 alpha state closed basic=2 legacy=3 pbr=1 '
              b'animated=1 storage=3 uniform=0 palette_checks=3 material_checks=2\n')
    arena = (b'M5 volume closed pages=2 bytes=1048576 peak=2097152 acquired=50 retired=50 reused=22 '
             b'misses=1 failures=0 live=0 draws=13 relocated=10 groups=1 grouped=3 cross=1 direct_groups=1 '
             b'solid_groups=1 solid_commands=4 mdi=2 commands=7 busy=1 full=0\n')
    shared.parse(ledger, geometry, 13, opaque=r)
    reconcile(arena, r, geometry)
    resident = ledger.replace(b'clears=2', b'clears=0').replace(b'released=1', b'released=0').replace(
        b'arrays=2', b'arrays=4')
    all_pages = dict(r, pages=9)
    reconcile(arena.replace(b'draws=13', b'draws=15'), all_pages, geometry)
    shared.parse(resident, geometry, 15, opaque=all_pages)
    shared_bad = [ledger.replace(old, new) for old, new in (
        (b'issued=15', b'issued=6'), (b'hits=11', b'hits=2'), (b'checks=10', b'checks=6'),
        (b'palette_checks=3', b'palette_checks=5'), (b'immutable=10', b'immutable=4'),
        (b'animated=1', b'animated=7'), (b'pbr=1', b'pbr=10'), (b'uniform=0', b'uniform=2'))]
    shared_bad.append(resident)
    arena_bad = [arena.replace(old, new) for old, new in (
        (b'draws=13', b'draws=15'), (b'relocated=10', b'relocated=5'),
        (b'relocated=10', b'relocated=12'), (b'draws=13', b'draws=10'))]
    arena_bad.append(arena.replace(b'grouped=3', b'grouped=6').replace(b'commands=7', b'commands=10'))
    count = 7
    for check, bad in ((parse, cases), (lambda log: shared.parse(log, geometry, 13, opaque=r), shared_bad),
                       (lambda log: reconcile(log, r, geometry), arena_bad),
                       (lambda log: shared.parse(log, geometry, 13), [ledger])):
        for log in bad:
            try:
                check(log)
            except RuntimeError:
                count += 1
                continue
            raise AssertionError('malformed opaque handoff accepted')
    print('PASS M5 opaque G-buffer, shared geometry and arena receipts,', count, 'negative controls')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    session = parser.add_mutually_exclusive_group()
    session.add_argument('--world', type=Path)
    session.add_argument('--city', type=Path)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    if not (args.world or args.city):
        m.require(not args.record, 'missing session')
        offline()
        return
    report, appearance = analyze((args.world or args.city).read_bytes(), bool(args.city))
    if args.record:
        prefix = proxy_appearance.STAGES[STAGE]
        name = 'world' if args.world else 'city'
        if appearance is not None:
            m.save(m.PIN.parent/f'{prefix}-appearance-world.json', appearance)
        m.save(m.PIN.parent/f'{prefix}-{name}.json', report)
    print(json.dumps({key: report[key] for key in ('opaque', 'arena', 'shared', 'state')}, indent=2))


if __name__ == '__main__':
    main()
