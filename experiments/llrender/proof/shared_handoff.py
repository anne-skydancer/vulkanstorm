# SPDX-License-Identifier: GPL-3.0-or-later
"""Reconcile the shared VBO/IBO draws with the live viewer and previous handoff checks."""
import argparse
import hashlib
import json
from pathlib import Path

import live_records
import m5_viewer as m
from owned_handoff import row
import proxy_appearance
import texture_handoff
import transparent_handoff as t


def parse(log, g, arena_draws=0, *, opaque=None):
    a = row(log, 'shared', 'supplied bytes failed arrays binds hits clears released stale immutable '
            'issued declined checks different uploads reused palette_bytes busy full')
    b = row(log, 'state', 'basic legacy pbr animated storage uniform palette_checks material_checks')
    # M5Opaque shares the VAO and storage counters. Its material and skin
    # state still come from the draw pools, outside the alpha ledger.
    alpha = g['rigid']+g['rigged']
    total = alpha + (opaque['issued'] if opaque is not None else 0)
    opaque_checks = opaque['checks'] if opaque is not None else 0
    samples = lambda kind: sum(g[p+'_'+kind] for p in t.PASSES)
    m.require(a['issued'] == total == a['binds']+a['hits'] and alpha == b['basic']+b['legacy']+b['pbr']
              and b['animated'] <= alpha and not a['declined'] and not a['stale'],
              'incomplete shared draw ownership')
    # M5Shared always clears transient VAOs. A pure page run can retain
    # every layout through shutdown, with one initial bind per VAO.
    retained = (arena_draws==total and a['arrays']==a['binds'] and
                not a['released'] and a['immutable']==a['checks'])
    m.require(a['bytes'] >= 2*a['supplied'] > 0 and not a['failed'] and
              0 < a['arrays'] <= a['binds'] and (0 < a['clears'] <= a['binds'] or
                                                 (retained and not a['clears'])),
              'invalid pool or layout counters')
    m.require(a['checks']-opaque_checks == samples('rigid')+samples('rigged') > 0 and not a['different'] and
              opaque_checks < a['immutable'] <= a['checks'] and b['palette_checks'] == samples('rigged') > 0
              and b['material_checks'] > 0, 'missing driver checks or different bindings')
    m.require(a['uploads']+a['reused'] == b['storage'] and b['storage']+b['uniform'] == g['rigged']
              and a['busy']+a['full'] <= b['uniform'] and a['uploads'] and a['reused']
              and a['palette_bytes'] >= a['uploads']*48 and a['palette_bytes'] % 48 == 0,
              'inconsistent palette use')
    return a,b


def offline():
    geometry = dict(rigid=3,rigged=3,**{p+'_'+k:1 for p in t.PASSES for k in ('rigid','rigged')})
    log = (b'M5 alpha shared closed supplied=3 bytes=300 failed=0 arrays=2 binds=4 hits=2 clears=2 '
           b'released=1 stale=0 immutable=6 issued=6 declined=0 checks=6 different=0 uploads=1 '
           b'reused=2 palette_bytes=96 busy=0 full=0\nM5 alpha state closed basic=2 legacy=3 pbr=1 '
           b'animated=1 storage=3 uniform=0 palette_checks=3 material_checks=2\n')
    parse(log,geometry)
    resident = log.replace(b'clears=2',b'clears=0').replace(b'released=1',b'released=0').replace(
        b'arrays=2',b'arrays=4')
    parse(resident,geometry,6)
    for bad,count in ((resident,0),(resident,5),(resident.replace(b'immutable=6',b'immutable=5'),6),
                      (resident.replace(b'released=0',b'released=1'),6),
                      (resident.replace(b'arrays=4',b'arrays=3'),6)):
        try:
            parse(bad,geometry,count)
        except RuntimeError:
            continue
        raise AssertionError('unproven retained layout accepted')
    cases = [b'',log+log,log[:-5]]
    for key in (b'hits=2', b'bytes=300', b'arrays=2', b'clears=2', b'failed=0', b'stale=0',
                b'declined=0', b'checks=6', b'immutable=6', b'different=0', b'reused=2',
                b'palette_bytes=96', b'full=0', b'pbr=1', b'animated=1', b'storage=3',
                b'uniform=0', b'palette_checks=3', b'material_checks=2'):
        cases.append(log.replace(key,key.split(b'=')[0]+(b'=0' if key in
            (b'bytes=300', b'arrays=2', b'material_checks=2') else b'=301')))
    for bad in cases:
        try:
            parse(bad,geometry)
        except RuntimeError:
            continue
        raise AssertionError('malformed report accepted')
    print('PASS shared publication,',len(cases)+5,'negative controls')


def supplemental(log,stage='M5Shared',*,opaque=None,arena_draws=0):
    """Broader material coverage only. Never replace the four-cascade world receipt."""
    digest = proxy_appearance.receipt(stage, proxy_appearance.session(log,stage))
    sun,_ = live_records.sun_samples(log,parity=True)
    inputs = live_records.closed_totals(log,'texture inputs')
    m.require(live_records.world(log,True)['frames']==inputs['frames'] and b'M5 device failure' not in log,
              'incomplete supplemental session')
    handoff = texture_handoff.parse(log,inputs,True)
    geometry = t.parse(log,handoff)
    shared,state = parse(log,geometry,arena_draws,opaque=opaque)
    m.require(geometry['offset'] and state['pbr'] and state['animated'] and handoff['fallback'],
              'missing extended alpha cases')
    return dict(spdx='GPL-3.0-or-later',binary_sha256=digest,log_sha256=hashlib.sha256(log).hexdigest(),
                handoff=handoff,geometry=geometry,shared=shared,state=state,sun=sun,
                scope='Supplemental alpha coverage only. No full world qualification.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    session = parser.add_mutually_exclusive_group()
    session.add_argument('--world',type=Path)
    session.add_argument('--city',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    if args.city:
        report = supplemental(args.city.read_bytes())
        if args.record:
            m.save(m.PIN.parent/'m5-shared-city.json',report)
        print(json.dumps(dict(shared=report['shared'],state=report['state']),indent=2))
        return
    if not args.world:
        m.require(not args.record,'missing session')
        offline()
        return
    log = args.world.read_bytes()
    result = live_records.validate_live(log)
    handoff = texture_handoff.parse(log,result['textures'],True)
    geometry = t.parse(log,handoff)
    shared,state = parse(log,geometry)
    appearance = proxy_appearance.analyze(log,'M5Shared',hashlib.sha256(log).hexdigest())
    report = dict(spdx='GPL-3.0-or-later',binary_sha256=appearance['binary_sha256'],
                  log_sha256=appearance['log_sha256'],handoff=handoff,geometry=geometry,
                  shared=shared,state=state,**result,
                  scope='Ordinary three-pass alpha draws. Pool allocation bytes include all consumers, '
                        'not peak memory. Checks sample live GL bindings, not all rendered pixels.')
    if args.record:
        m.save(m.PIN.parent/'m5-shared-appearance-world.json',appearance)
        m.save(m.PIN.parent/'m5-shared-world.json',report)
    print(json.dumps(dict(shared=shared,state=state),indent=2))


if __name__ == '__main__':
    main()
