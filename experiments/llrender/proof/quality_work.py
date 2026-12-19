# SPDX-License-Identifier: GPL-3.0-or-later
"""Read quality-mode counters from the exhaustive schedule."""
import csv
import ctypes as C
import io
import math
import runpy
import sys
from unittest.mock import patch

import numpy as np

from replay import require

FIELDS = ('point_repairs','failed_repairs','repair_ms','casters','caster_lamp_pairs',
          'point_pairs','point_visits','peak_face','primitives')


def workload(data):
    reader = csv.DictReader(io.StringIO(data.decode('ascii')))
    require(set(FIELDS).issubset(reader.fieldnames or []),'wrong quality stream')
    rows = []
    for r in reader:
        if r['mode']=='missing':
            continue
        row = {k:int(r[k]) for k in (*FIELDS,'caster_visits') if k!='repair_ms'}
        ms = float(r['repair_ms'])
        require(math.isfinite(ms) and ms>=0 and 0<=row['failed_repairs']<=row['point_repairs'],
                'bad repair counts')
        row['repair_ms'] = ms
        casters,pairs,visits = row['casters'],row['caster_lamp_pairs'],row['caster_visits']
        require(0<=row['peak_face']<=casters<=pairs<=visits and bool(visits)==bool(casters),
                'invalid caster totals')
        require(0<=row['point_pairs']<=row['point_visits']<=visits and
                0<=pairs-row['point_pairs']<=visits-row['point_visits'] and
                row['primitives']>=-1,'invalid point or primitive statistics')
        rows.append(row)

    def summary(data):
        return np.percentile(data,[50,95,100]).round(5).tolist() if data else None

    timed = [r for r in rows if r['caster_visits']]
    changed = [r for r in rows if r['point_repairs']]
    samples = [r['primitives'] for r in timed if r['primitives']>=0]
    return dict(updates=len(rows),with_casters=len(timed),repair_updates=len(changed),
                repairs=sum(r['point_repairs'] for r in rows),
                failed_repairs=sum(r['failed_repairs'] for r in rows),
                missing_primitive_queries=len(timed)-len(samples),
                median_p95_max=dict(primitives=summary(samples),
                    repair_ms_when_active=summary([r['repair_ms'] for r in changed]),
                    lamps_per_caster=summary([r['caster_lamp_pairs']/r['casters'] for r in timed]),
                    **{k:summary([r[k] for r in timed]) for k in
                       ('casters','caster_lamp_pairs','caster_visits','point_pairs','point_visits','peak_face')}))


def checks():
    head = 'mode,caster_visits,'+','.join(FIELDS)+'\n'
    entry = 'measure,12,4,0,1.25,3,7,5,9,2,100\n'
    rows = head+entry+entry.replace('100','-1')
    report = workload(rows.encode())
    require(report['repairs']==8 and report['missing_primitive_queries']==1 and
            report['median_p95_max']['primitives']==[100]*3,'missing query handling')
    for bad in (entry.replace(',4,0,',',4,5,'),entry.replace(',5,9,',',8,9,'),
                entry.replace(',2,100',',4,100')):
        try:
            workload((head+bad).encode())
        except ValueError:
            continue
        raise AssertionError('bad workload accepted')


def driver():
    from transmission_test import REPO
    with patch('sys.argv',['gl_test_context.py']):
        ctx = runpy.run_path(str(REPO/'scripts/perf/gl_test_context.py'))
    try:
        fn,U,I,P = (ctx[k] for k in ('fn','U','I','P'))
        program = ctx['program']([(0x8B31,'#version 460\nvoid main(){gl_Position=vec4(0,0,0,1);}')])
        ctx['use'](program)
        vao = U()
        fn('glCreateVertexArrays',None,I,P)(1,C.byref(vao))
        fn('glBindVertexArray',None,U)(vao)
        fn('glEnable',None,U)(0x8C89)
        ids = (U*3)()
        fn('glGenQueries',None,I,P)(3,ids)
        target = 0x82EF
        bits,active = I(),I()
        get = fn('glGetQueryiv',None,U,U,P)
        get(target,0x8864,C.byref(bits))
        get(target,0x8865,C.byref(active))
        require(bits.value>0 and active.value==0,'primitive counter unavailable')
        stamp = fn('glQueryCounter',None,U,U)
        stamp(ids[0],0x8E28)
        fn('glBeginQuery',None,U,U)(target,ids[2])
        fn('glDrawArraysInstanced',None,U,I,I,I)(4,0,12,7)
        fn('glEndQuery',None,U)(target)
        stamp(ids[1],0x8E28)
        results = [C.c_uint64() for _ in ids]
        for q,value in zip(ids,results,strict=True):
            fn('glGetQueryObjectui64v',None,U,U,P)(q,0x8866,C.byref(value))
        require(results[2].value==28 and results[1].value>=results[0].value and
                not ctx['gl'].glGetError(),'submitted primitive accounting')
    finally:
        ctx['gl'].wglMakeCurrent(None,None)
        ctx['gl'].wglDeleteContext(ctx['context'])
        ctx['user'].ReleaseDC(ctx['window'],ctx['hdc'])
        ctx['user'].DestroyWindow(ctx['window'])


if __name__=='__main__':
    checks()
    driver()
    print('Workload reader and GL submitted primitive count passed')
