# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate the composite draw stream or read anonymous counters from an ordinary viewer log."""
import argparse
from collections import Counter
import json
import math
from pathlib import Path
import subprocess
import tempfile

import shadow_work as work
from replay import require

TAG = 'CompositeGroundV1 '
FIELDS = ('frames planes posed incomplete lamps published box fullscreen missing unsupported '
          'ownerMiss supportMiss censusMiss uploadMiss cubeMiss deferred guards other uncertain '
          'clear covered batches triangles unknown poseCpuMs submitCpuMs ownPosed ownIncomplete '
          'ownLights ownDeferred frameMs').split()
REASONS = 'volumeMiss pendingEmpty pendingCaster tileMiss poseMiss layerMiss'.split()
DEMAND = REASONS + 'pointDraws noCube heightMiss noCaster candidates requested'.split()


def parse(line):
    tokens = line.split(TAG,1)[1].split()
    raw = dict(pair.split('=',1) for pair in tokens)
    require(set(raw) in (set(FIELDS),set(FIELDS+DEMAND)) and len(tokens)==len(raw),'bad composite record')
    row = {k:(float if k.endswith('Ms') else int)(v) for k,v in raw.items()}
    require(all(math.isfinite(x) and x>=0 for x in row.values()),'invalid count or time')
    require(0<row['frames']<=64 and row['frames']==row['planes']+row['ownerMiss']+row['supportMiss']
            and row['ownPosed']<=row['posed'] and row['ownIncomplete']<=row['incomplete']
            and row['ownLights']<=row['published'] and row['ownDeferred']<=row['deferred']
            and row['guards']<=row['incomplete'] and row['lamps']>=row['published']+row['unsupported']
            and row['published']==row['box']+row['fullscreen'] and row['batches']>=row['published'],
            'inconsistent composite counters')
    if 'pointDraws' in row:
        require(row['cubeMiss']==sum(row[k] for k in REASONS)
                and row['pointDraws']==row['lamps']+row['noCube']+row['cubeMiss']
                and row['lamps']>=sum(row[k] for k in ('heightMiss','noCaster','published','unsupported'))
                and row['candidates']>=row['requested']>=row['posed']+row['incomplete']
                and (row['censusMiss'] or row['requested']==row['posed']+row['incomplete']),
                'inconsistent composite demand accounting')
    return row


def summary(lines):
    rows = [parse(line) for line in lines if TAG in line]
    require(rows,'no composite frame records')
    require(len({'pointDraws' in row for row in rows})==1,'mixed composite counter versions')
    totals = Counter()
    for row in rows:
        totals.update(row)
    samples = totals['clear']+totals['covered']
    floor = samples+totals['uncertain']
    per = {k:round(totals[k]/totals['frames'],5) for k in ('poseCpuMs','submitCpuMs','published','triangles')}
    report = dict(blocks=len(rows),totals=dict(totals),per_eligible_frame=per,
                eligible_fps=1000*totals['frames']/totals['frameMs'] if totals['frameMs'] else None,
                wearer_submitted=totals['ownLights']>0,
                floor_shader_samples=floor,accepted_fraction=samples/floor if floor else None,
                covered_seen=totals['covered']>0,
                scope='One in 64 fragment locations per point draw. Delayed counts can cross blocks or miss the tail.')
    if 'pointDraws' in totals:
        report['demand'] = dict(unrequested_candidates=totals['candidates']-totals['requested'],
                                rejected_cubes={k:totals[k] for k in REASONS},
                                scope='First failing cube face per submitted point light. Candidates count people per supported display.')
    return report


def checks():
    # Build exactly the viewer packing, guard and publication functions.
    # Driver calls are replaced by assertions on their inputs.
    source = (work.VIEW/'llcompositepass.h').read_text(encoding='utf-8')
    attachments = (work.VIEW/'llcompositeattachment.h').read_text(encoding='utf-8')
    vertex = (work.VIEW/'llcompositegpu.h').read_text(encoding='utf-8')
    header = (vertex[vertex.index('struct Vertex'):vertex.index('struct GLState')]+
              attachments[attachments.index('inline bool solid'):attachments.index('// Display thread')]+
              source[source.index('struct Candidate'):source.index('struct Coverage')])
    methods = (source[source.index('    template<class Faces, class Tile>'):source.index('    bool appendVolume(')]+
               source[source.index('    void guard('):source.index('    bool bind(')]+
               source[source.index('    template<class Include>'):source.index('\n};\n\ninline thread_local Pass')])
    with tempfile.TemporaryDirectory(dir=work.REPO/'.fixture-tmp/m01') as temp:
        dest=Path(temp)
        (dest/'caster.inc').write_text(header,encoding='utf-8')
        (dest/'submit.inc').write_text(methods,encoding='utf-8')
        exe=dest/'submit.exe'
        subprocess.run(['g++','-std=c++20','-O2','-Wall','-Wextra','-Werror','-I',dest,'-I',work.VIEW,
                        work.HERE/'composite_work_test.cpp','-o',exe],check=True)
        lines=subprocess.check_output([exe],text=True).splitlines()
    result=summary(lines)
    require(result['totals']['published']==2 and result['totals']['guards']==1 and
            result['totals']['unsupported']==1 and result['accepted_fraction']==.75 and
            result['covered_seen'] and result['eligible_fps']==25 and result['wearer_submitted'],
            'bad submission results')
    require(result['demand']['unrequested_candidates']==1 and result['totals']['requested']==2 and
            result['totals']['pendingEmpty']==7,'incorrect caster union or pending status')
    legacy=' '.join(x for x in lines[0].split() if x.split('=')[0] not in DEMAND)
    require('demand' not in summary([legacy]),'invented historical demand')
    for bad in (lines[0].replace('box=1','box=5'), lines[0]+' box=1', lines[0][:-8],
                lines[0].replace('pendingEmpty=7','pendingEmpty=5'),
                lines[0].replace('requested=2','requested=0')):
        try:
            parse(bad)
        except ValueError:
            continue
        raise AssertionError('bad record accepted')
    print('Composite demand union, whole-cube rejection, material, guard, packing and log tests passed')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log',type=Path,nargs='?')
    parser.add_argument('--test',action='store_true')
    args=parser.parse_args()
    if args.test:
        checks()
    if args.log:
        with args.log.open(encoding='utf-8',errors='replace') as stream:
            lines=[s for s in stream if TAG in s or work.TAG in s]
        report=summary(lines)
        if any(work.TAG in s for s in lines):
            report['detailed']=work.summarize(lines)
        print(json.dumps(report,indent=2,allow_nan=False))
    elif not args.test:
        parser.error('specify --test or a log')
