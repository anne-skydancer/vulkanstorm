# SPDX-License-Identifier: GPL-3.0-or-later
"""Read only anonymous ShadowWorkV1 aggregates from an ordinary receiver viewer log."""
import argparse
from collections import Counter
import json
import math
from pathlib import Path
import subprocess
import tempfile

from replay import require

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
VIEW = REPO/'indra/newview'
STAGES = 'budget burst point_repair before_pose pose'.split()
KINDS = 'point wide narrow'.split()
CAUSES = 'new lod_up add_remove edit mover lamp avatar resize other'.split()
HOOKS = 'unknown partition move geometry rebuild mesh texture shape server global'.split()
FIELDS = dict(calls=STAGES, fixed=KINDS, poses=KINDS, base=KINDS, causes=CAUSES,
              sources=HOOKS, cpuMs=STAGES, gpuNs=STAGES)
SCALAR = set('frames boxes global hits repeats failed timed missed active retained promoted under extra stale fallback'.split())
TAG = 'ShadowWorkV1 '


def decode(line):
    raw = line.split(TAG,1)[1].strip().split()
    row = dict(item.split('=',1) for item in raw)
    require(set(row)==SCALAR|FIELDS.keys() and len(row)==len(raw),'unexpected shadow fields')
    result = Counter({k:int(row[k]) for k in SCALAR})
    for key,labels in FIELDS.items():
        cast = float if key=='cpuMs' else int
        for label,value in zip(labels,row[key].split(','),strict=True):
            result[key+'.'+label] = cast(value)
    require(all(math.isfinite(n) and n>=0 for n in result.values()),'invalid count or time')
    require(0<result['frames']<=64 and result['timed']+result['missed']==result['frames'],
            'timestamp samples do not cover the block')
    def total(field):
        return sum(result[field+'.'+k] for k in FIELDS[field])
    require(total('fixed')==total('causes')==total('sources')==total('calls')-result['calls.pose']
            and total('base')==result['calls.before_pose'] and total('poses')==result['calls.pose']
            and result['repeats']<=total('fixed') and result['calls.point_repair']<=result['fixed.point']
            and all(result['base.'+k]<=result['fixed.'+k] for k in KINDS),'inconsistent dispatches')
    require(result['active']<=result['retained'] and result['under']<=result['active']
            and result['promoted']<=result['retained'],'inconsistent receiver counts')
    return result


def summarize(lines):
    blocks = [decode(s) for s in lines if TAG in s]
    require(blocks,'no receiver measurements')
    t = Counter()
    for block in blocks:
        t.update(block)
    result = {k:t[k] for k in sorted(SCALAR)}
    for key,labels in FIELDS.items():
        result[key] = {label:t[key+'.'+label] for label in labels}
    result.update(blocks=len(blocks),gpu_ms_per_timed_update={
        stage:round(result['gpuNs'][stage]*1e-6/t['timed'],5) if t['timed'] else None for stage in STAGES},
        fixed_calls_per_update=round(sum(result['fixed'].values())/t['frames'],5),
        integrity_failures=sum(t[k] for k in ('stale','fallback','under','failed')))
    return result


def checks():
    # Test the actual ring implementation with instant, busy and partial
    # batches. The fake GL fails if a read would wait for a result.
    source = (VIEW/'llprojectorshadows.cpp').read_text(encoding='utf-8')
    code = source[source.index('void llshadowcost::Meter::collect'):source.index('namespace render_extract')]
    with tempfile.TemporaryDirectory(dir=REPO/'.fixture-tmp/m01') as scratch:
        dst = Path(scratch)
        (dst/'shadow_meter.inc').write_text(code,encoding='utf-8')
        exe = dst/'shadow_work_test.exe'
        subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-O2','-I',VIEW,
                        '-I',dst,HERE/'shadow_work_test.cpp','-o',exe],check=True)
        rows = subprocess.check_output([exe],text=True).splitlines()
    report = summarize(rows)
    require(report['frames']==135 and report['timed']==71 and report['missed']==64 and
            report['sources']['texture']==135 and report['repeats']==135 and
            set(report['gpu_ms_per_timed_update'].values())=={.01} and
            summarize([rows[1]])['gpu_ms_per_timed_update']['pose'] is None, 'incomplete meter coverage')
    for bad in [rows[0].replace('timed=64','timed=63'), rows[0].replace('calls=64','calls=0'), rows[0][:-7]]:
        try:
            decode(bad)
        except ValueError:
            continue
        raise AssertionError('bad telemetry accepted')
    print('Shadow work attribution, first hit, nonblocking ring, partial flush and corrupt input checks passed')


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log',type=Path,nargs='?')
    parser.add_argument('--test',action='store_true')
    args = parser.parse_args()
    if args.test:
        checks()
    if args.log:
        with args.log.open(encoding='utf8',errors='replace') as source:
            print(json.dumps(summarize(source),indent=2,allow_nan=False))
    elif not args.test:
        parser.error('specify --test or a log')
