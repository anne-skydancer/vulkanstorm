# SPDX-License-Identifier: GPL-3.0-or-later
"""Check page lifetimes and reconcile physical draws with the logical M5 stream."""
import argparse
import hashlib
import json
from pathlib import Path
import re

import m5_viewer as m
import live_records
import proxy_appearance
import shared_handoff as shared
import texture_handoff
import transparent_handoff

COLUMNS = ('pages bytes peak acquired retired reused misses failures live draws relocated groups grouped '
           'cross direct_groups solid_groups solid_commands mdi commands busy full').split()


def reconcile(log, issued):
    lines = re.findall(rb'M5 volume closed ([^\r\n]+)',log)
    m.require(len(lines)==1, 'missing or repeated arena close')
    cells = lines[0].split()
    m.require(len(cells)==len(COLUMNS) and all(re.fullmatch(key.encode()+rb'=[0-9]+',cell)
              for key,cell in zip(COLUMNS,cells)), 'invalid arena counters')
    a = {key:int(cell.split(b'=')[1]) for key,cell in zip(COLUMNS,cells)}
    m.require(0<a['pages']<=192 and 0<a['bytes']<=a['peak']<=512*1024**2 and a['failures']==0 and
              a['live']+a['retired']==a['acquired']>0 and a['reused']<=a['retired'],
              'invalid page lifecycle')
    m.require(0<a['relocated']<=a['draws']<=issued and a['grouped']<=a['draws'] and
              a['cross']<=a['groups'] and 2*a['groups']<=a['grouped']<=32*a['groups'] and
              2*a['solid_groups']<=a['solid_commands']<=64*a['solid_groups'] and
              a['commands']==a['grouped']+a['solid_commands'] and
              a['mdi']==a['groups']+a['solid_groups'] and a['direct_groups']<=a['busy']+a['full'],
              'invalid command routing')
    return a


def offline():
    values = (2,1048576,2097152,50,39,22,1,0,11,45,38,5,14,2,1,8,33,13,47,1,0)
    line = b'M5 volume closed '+b' '.join(f'{k}={v}'.encode() for k,v in zip(COLUMNS,values))
    reconcile(line,48)
    cases = [b'',line+b'\n'+line,line[:-1],line+b' other=123']
    for k in ('pages','bytes','reused','live','failures','draws','relocated','groups','grouped','cross',
              'direct_groups','solid_groups','solid_commands','mdi','commands'):
        cases.append(re.sub(rb'\b'+k.encode()+rb'=\d+',k.encode()+b'=99999999',line))
    for bad in cases:
        try:
            reconcile(bad,48)
        except RuntimeError:
            continue
        raise AssertionError('malformed arena report accepted')
    print('PASS M5 arena receipts,',len(cases),'negative controls')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    session = parser.add_mutually_exclusive_group()
    session.add_argument('--world',type=Path)
    session.add_argument('--city',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    if not (args.world or args.city):
        m.require(not args.record,'missing session')
        offline()
        return
    log = (args.world or args.city).read_bytes()
    stage = 'M5Batches'
    if args.world:
        result = live_records.validate_live(log)
        handoff = texture_handoff.parse(log,result['textures'],True)
        geometry = transparent_handoff.parse(log,handoff)
        pages = reconcile(log,geometry['rigid']+geometry['rigged'])
        ledger,state = shared.parse(log,geometry,pages['draws'])
        appearance = proxy_appearance.analyze(log,stage,hashlib.sha256(log).hexdigest())
        report = dict(spdx='GPL-3.0-or-later',binary_sha256=appearance['binary_sha256'],
                      log_sha256=appearance['log_sha256'],handoff=handoff,geometry=geometry,
                      shared=ledger,state=state,**result,
                      scope='Full world counters and sampled bindings. No claim of whole-frame image parity.')
    else:
        report = shared.supplemental(log,stage)
    a = report['arena'] = reconcile(log,report['shared']['issued'])
    if args.city:
        m.require(a['mdi']>0,'no multi-draw submission in extended coverage run')
    m.require(not any(k in log for k in (b'M5 device failure',b'GL_INVALID_OPERATION',b'GL_INVALID_VALUE',
                                        b'GL_INVALID_ENUM',b'GL_OUT_OF_MEMORY')), 'driver error')
    if args.record:
        name = 'world' if args.world else 'city'
        if args.world:
            m.save(m.PIN.parent/'m5-batches-appearance-world.json',appearance)
        m.save(m.PIN.parent/f'm5-batches-{name}.json',report)
    print(json.dumps({key:report[key] for key in ('arena','shared','state')},indent=2))


if __name__ == '__main__':
    main()
