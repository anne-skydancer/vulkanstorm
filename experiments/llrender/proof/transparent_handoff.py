# SPDX-License-Identifier: GPL-3.0-or-later
"""Reconcile submitted geometry with ordered records, actual bindings and a closed viewer."""
import argparse
import hashlib
import json
from pathlib import Path
import re

import live_records
import m5_viewer as m
import proxy_appearance
import texture_handoff

FIELDS = ('frames rejected total depth accum issued_total issued_depth issued_accum rigid rigged indices '
          'wide offset residual gaps replay device state range pose binding '
          'total_rigid depth_rigid accum_rigid total_rigged depth_rigged accum_rigged different').split()
PASSES = ('total', 'depth', 'accum')


def parse(log, textures):
    rows = re.findall(rb'M5 alpha geometry closed ([^\r\n]+)', log)
    m.require(len(rows) == 1, 'expected a single closed geometry report')
    fields = rows[0].split()
    m.require(len(fields) == len(FIELDS) and
              all(re.fullmatch(key.encode()+rb'=[0-9]+', field) for key, field in zip(FIELDS, fields)),
              'missing or malformed geometry field')
    r = dict(zip(FIELDS, (int(field.split(b'=')[1]) for field in fields)))
    issued = sum(r['issued_'+p] for p in PASSES)
    declined = sum(r[k] for k in ('replay','device','state','range','pose','binding'))
    m.require(not r['rejected'] and r['frames'] == textures['frames'] > 0 and
              all(r[p] == textures['commands'] >= r['issued_'+p] > 0 for p in PASSES)
              and issued+declined == 3*textures['commands'], 'unreconciled draw counts')
    m.require(issued == r['rigid']+r['rigged'] and r['indices'] >= 3*issued and
              not r['indices'] % 3 and max(r['wide'],r['offset']) <= issued, 'impossible indexed draws')
    m.require(3*r['gaps'] <= textures['unused'], 'inconsistent sparse slots')
    m.require(not r['different'] and all(0 < r[p+'_'+kind] <= 16 for p in PASSES for kind in ('rigid','rigged'))
              and all(r[p+'_rigid']+r[p+'_rigged'] <= r['issued_'+p] for p in PASSES),
              'missing or mismatched geometry state verification')
    m.require(r['rigid'] and r['rigged'] and not declined and not textures['blocked'],
              'world gate requires both mesh classes and complete three-pass ownership')
    return r


def offline():
    textures = dict(frames=1,commands=2,blocked=0,unused=3)
    row = (b'M5 alpha geometry closed frames=1 rejected=0 total=2 depth=2 accum=2 issued_total=2 issued_depth=2 '
           b'issued_accum=2 rigid=3 rigged=3 indices=18 wide=0 offset=3 residual=4 gaps=1 replay=0 device=0 '
           b'state=0 range=0 pose=0 binding=0 total_rigid=1 depth_rigid=1 accum_rigid=1 '
           b'total_rigged=1 depth_rigged=1 accum_rigged=1 different=0\n')
    parse(row, textures)
    for bad in (b'', row+row, row+b'M5 alpha geometry closed corrupt\n',
                row.replace(b'depth=2',b'depth=1'), row.replace(b'issued_total=2',b'issued_total=3'),
                row.replace(b'issued_accum=2',b'issued_accum=1'), row.replace(b'different=0',b'different=1'),
                row.replace(b'rigged=3',b'rigged=2'), row.replace(b'indices=18',b'indices=19'),
                row.replace(b'offset=3',b'offset=7'), row.replace(b'accum_rigged=1',b'accum_rigged=0'),
                row.replace(b'pose=0',b'pose=1'), row.replace(b'wide=0',b'wide=-1'),
                row.replace(b'gaps=1',b'gaps=2'), row.replace(b'rejected=0',b'rejected=1')):
        try:
            parse(bad, textures)
        except RuntimeError:
            continue
        raise AssertionError('malformed report accepted')
    print('PASS transparent geometry report and 15 negative controls')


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
    geometry = parse(log,handoff)
    appearance = proxy_appearance.analyze(log,'M5Transparent',hashlib.sha256(log).hexdigest())
    report = dict(spdx='GPL-3.0-or-later',binary_sha256=appearance['binary_sha256'],
                  log_sha256=appearance['log_sha256'],handoff=handoff,geometry=geometry,**result,
                  scope='Ordinary three-pass LLDrawInfo submissions with borrowed viewer state. '
                        'Driver samples are bounded. Separate scene, residual and glow draws stay with the viewer.')
    if args.record:
        m.save(m.PIN.parent/'m5-transparent-appearance-world.json',appearance)
        m.save(m.PIN.parent/'m5-transparent-world.json',report)
    print(json.dumps(geometry,indent=2))


if __name__ == '__main__':
    main()
