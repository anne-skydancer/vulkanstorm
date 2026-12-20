# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate a closed session against the retained mesh, material and pose ledgers."""
import argparse
import hashlib
import json
from pathlib import Path
import re

import live_records
import m5_viewer as m
import proxy_appearance
import texture_handoff
import transparent_handoff as t


def row(log, name, columns):
    rows = re.findall(b'M5 alpha '+name.encode()+rb' closed ([^\r\n]+)', log)
    m.require(len(rows) == 1, 'missing or repeated '+name+' receipt')
    keys, values = columns.split(), rows[0].split()
    m.require(len(keys) == len(values) and
              all(re.fullmatch(k.encode()+rb'=[0-9]+', v) for k,v in zip(keys,values)),
              'malformed '+name+' receipt')
    return dict(zip(keys, (int(v.split(b'=')[1]) for v in values)))


def parse(log, g):
    a = row(log, 'storage', 'copies hits bytes peak arrays evictions issued declined checks different '
            'uploads reused palette_bytes busy full')
    b = row(log, 'state', 'basic legacy pbr animated storage uniform palette_checks material_checks')
    total = g['rigid']+g['rigged']
    samples = lambda kind: sum(g[p+'_'+kind] for p in t.PASSES)
    m.require(a['issued'] == total == a['copies']+a['hits'] == b['basic']+b['legacy']+b['pbr']
              and b['animated'] <= total and not a['declined'], 'incomplete M5 draw ownership')
    m.require(a['arrays'] >= a['copies'] > 0 and a['hits'] and a['evictions'] <= a['copies']
              and 0 < a['peak'] <= min(a['bytes'],128<<20), 'inconsistent mesh residency')
    m.require(a['checks'] == samples('rigid')+samples('rigged') > 0 and not a['different'] and
              b['palette_checks'] == samples('rigged') > 0 and b['material_checks'] > 0,
              'missing driver checks or different bindings')
    m.require(a['uploads']+a['reused'] == b['storage'] and b['storage']+b['uniform'] == g['rigged']
              and a['busy']+a['full'] <= b['uniform'] and a['uploads'] and a['reused']
              and a['palette_bytes'] >= a['uploads']*48 and a['palette_bytes'] % 48 == 0,
              'inconsistent palette use')
    return a,b


def offline():
    geometry = dict(rigid=3,rigged=3,**{p+'_'+k:1 for p in t.PASSES for k in ('rigid','rigged')})
    log = (b'M5 alpha storage closed copies=2 hits=4 bytes=300 peak=200 arrays=3 evictions=1 issued=6 '
           b'declined=0 checks=6 different=0 uploads=1 reused=2 palette_bytes=96 busy=0 full=0\n'
           b'M5 alpha state closed basic=2 legacy=3 pbr=1 animated=1 storage=3 uniform=0 '
           b'palette_checks=3 material_checks=2\n')
    parse(log,geometry)
    parse(log.replace(b'reused=2',b'reused=1').replace(b'busy=0',b'busy=1').replace(
        b'storage=3 uniform=0',b'storage=2 uniform=1'),geometry)
    invalid = [b'',log+log,log[:-5]]
    for key in (b'hits=4', b'peak=200', b'arrays=3', b'evictions=1', b'declined=0', b'checks=6',
                b'different=0', b'reused=2', b'palette_bytes=96', b'full=0', b'pbr=1', b'animated=1',
                b'storage=3', b'uniform=0', b'palette_checks=3', b'material_checks=2'):
        invalid.append(log.replace(key,key.split(b'=')[0]+(b'=0' if key in
            (b'arrays=3', b'material_checks=2') else b'=301')))
    for bad in invalid:
        try:
            parse(bad,geometry)
        except RuntimeError:
            continue
        raise AssertionError('malformed report accepted')
    print('PASS retained alpha and uniform fallback,',len(invalid),'negative controls')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--world',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    if not args.world:
        m.require(not args.record,'missing session')
        offline()
        return
    log = args.world.read_bytes()
    result = live_records.validate_live(log)
    handoff = texture_handoff.parse(log,result['textures'],True)
    geometry = t.parse(log,handoff)
    storage,state = parse(log,geometry)
    appearance = proxy_appearance.analyze(log,'M5Owned',hashlib.sha256(log).hexdigest())
    report = dict(spdx='GPL-3.0-or-later',binary_sha256=appearance['binary_sha256'],
                  log_sha256=appearance['log_sha256'],handoff=handoff,geometry=geometry,
                  storage=storage,state=state,**result,
                  scope='Ordinary three-pass alpha draws. Bounded driver checks. Viewer owns source '
                        'publications, shader programs, texture images, residual draws and glow.')
    if args.record:
        m.save(m.PIN.parent/'m5-owned-appearance-world.json',appearance)
        m.save(m.PIN.parent/'m5-owned-world.json',report)
    print(json.dumps(dict(storage=storage,state=state),indent=2))


if __name__ == '__main__':
    main()
