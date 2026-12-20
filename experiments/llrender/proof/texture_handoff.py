# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the real display binder with mocked GL units or audit a private M5Texture session."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

import live_records
import m5_viewer as m
import proxy_appearance

FIELDS = ('frames commands ready fallback blocked direct grey null_image flat unused unresolved '
          'total_checks depth_checks accum_checks total_defaults depth_defaults accum_defaults '
          'different samplers').split()


def parse(log, inputs, checked):
    rows = re.findall(rb'M5 texture handoff closed ([^\r\n]+)', log)
    m.require(len(rows) == 1, 'missing or duplicated texture handoff')
    pairs = re.findall(rb'(\w+)=(\d+)', rows[0])
    m.require([k.decode() for k, _ in pairs] == FIELDS, 'incomplete texture handoff counters')
    r = dict(zip(FIELDS, (int(v) for _, v in pairs)))
    slots = sum(r[k] for k in ('direct', 'grey', 'null_image', 'flat', 'unused', 'unresolved'))
    misses = r['grey'] + r['null_image']
    m.require(inputs['frames'] == r['frames'] and inputs['commands'] == r['commands'] > 0 and
              r['ready']+r['blocked'] == r['commands'] and r['ready'] >= r['fallback'] and
              slots % 3 == 0 and slots >= 3*r['commands'] and
              misses >= r['fallback'] and (r['blocked'] or not r['unresolved']) and
              (r['fallback'] or r['blocked'] or not misses), 'unreconciled sampler routes')
    m.require(r['different'] == r['samplers'] == 0, 'unexpected driver binding or sampler')
    for stage in ('total', 'depth', 'accum'):
        checks, defaults = r[stage+'_checks'], r[stage+'_defaults']
        m.require(max(checks,defaults) <= 32 and (not checked or checks > 0),
                  'invalid driver sampling coverage')
    if checked and misses:
        m.require(sum(r[k+'_defaults'] for k in ('total','depth','accum')) > 0,
                  'no fallback checked against driver')
    return r


def offline():
    compiler = os.environ.get('CXX') or shutil.which('g++') or shutil.which('clang++')
    if not compiler:
        raise SystemExit('A C++20 g++ or clang++ is required')
    source = (m.REPO/'indra/newview/render_extract/m5_alpha.cpp').read_text(encoding='utf-8-sig')
    body = source[source.index('unsigned Bindings::key'):source.index('void begin() noexcept')]
    m.TMP.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(dir=m.TMP,prefix='texture-binder-') as name:
        work = Path(name)
        (work/'binder.inc').write_text(body,encoding='utf-8')
        env = dict(os.environ,TEMP=name,TMP=name,TMPDIR=name)
        exe = work / ('test.exe' if os.name == 'nt' else 'test')
        subprocess.run([compiler,'-std=c++20','-Wall','-Wextra','-Werror','-pedantic','-O2',
                        '-I',name,m.HERE/'texture_handoff_test.cpp','-o',exe],check=True,cwd=work,env=env)
        subprocess.run([exe],check=True,cwd=work,env=env,timeout=60)
    inputs = dict(frames=1,commands=2)
    row = (b'M5 texture handoff closed frames=1 commands=2 ready=2 fallback=1 blocked=0 direct=3 grey=3 '
           b'null_image=0 flat=0 unused=0 unresolved=0 total_checks=1 depth_checks=1 accum_checks=1 '
           b'total_defaults=1 depth_defaults=1 accum_defaults=1 different=0 samplers=0\n')
    parse(row,inputs,True)
    for bad in (b'',row*2,row.replace(b'ready=2',b'ready=1'),row.replace(b'grey=3',b'grey=0'),
                row.replace(b'different=0',b'different=1'),row.replace(b'samplers=0',b'samplers=1'),
                row.replace(b'accum_checks=1',b'accum_checks=0'),row.replace(b'checks=1',b'checks=60'),
                row.replace(b'defaults=1',b'defaults=0')):
        try:
            parse(bad,inputs,True)
        except RuntimeError:
            continue
        raise AssertionError('malformed or unverified report accepted')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--world',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    if not args.world:
        m.require(not args.record,'no session supplied')
        offline()
        return
    log = args.world.read_bytes()
    result = live_records.validate_live(log)
    handoff = parse(log,result['textures'],True)
    appearance = proxy_appearance.analyze(log,'M5Texture',hashlib.sha256(log).hexdigest())
    report = dict(spdx='GPL-3.0-or-later',binary_sha256=appearance['binary_sha256'],
                  log_sha256=appearance['log_sha256'],handoff=handoff,**result,
                  scope='Three-phase texture routes and synchronous display handoff. '
                        'Driver samples are bounded, not a census of pixels or proof of image lifetime.')
    if args.record:
        m.save(m.PIN.parent/'m5-texture-appearance-world.json',appearance)
        m.save(m.PIN.parent/'m5-texture-world.json',report)
    print(json.dumps(handoff,indent=2))


if __name__ == '__main__':
    main()
