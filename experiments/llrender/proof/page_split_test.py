# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the same moving receiver control with one combined map and two separate maps."""
import argparse
import ctypes as C
import hashlib
import json
import os
from pathlib import Path
import tempfile

import numpy as np

from page_build import Writer, compile_stages
from page_build_test import A, B, Rect, dirty, frame, geometry, overflow_scene, stamps, walk
from transmission_test import REPO, build
from vectors import check

OUTPUT = Path(__file__).resolve().parents[1]/'evidence/page-split.json'
# All contributing taps in this fixture hit +Z or +X. Use the same
# 30 physical slots as the combined test, with disjoint sparse mappings.
KEYS = (*range(4),*range(16,20),24,28)
STATIC = {k:i for i,k in enumerate(KEYS)}
OVERLAY = {k:i+len(KEYS) for i,k in enumerate(KEYS)}
BYTES = 30*16


def freeze(w,layered,rev,fixed):
    d = w.dev
    headers = np.zeros((60,4),np.uint32)
    d.allocate(d.buffers[0],headers.nbytes,headers.ctypes.data,0x88E8)
    geometry(w,fixed)
    w.prepare(KEYS,rev,STATIC)
    w.submit(layered)
    # Copy only the 10 live headers and their unused neighbours. The
    # images stay in place. Subsequent updates own the low table only.
    d.barrier(0x0200)
    copy = d.ctx['fn']('glCopyNamedBufferSubData',None,C.c_uint,C.c_uint,
                       C.c_ssize_t,C.c_ssize_t,C.c_ssize_t)
    copy(d.buffers[0],d.buffers[0],0,BYTES,BYTES)
    d.barrier(0x2000)


def frozen_hash(w):
    # Test readback only, after consumption.
    _,depth,rgba = w.snapshot()
    table = np.empty((30,4),np.uint32)
    w.dev.read(w.dev.buffers[0],BYTES,BYTES,table.ctypes.data)
    h = hashlib.sha256(table)
    h.update(depth[:len(KEYS)])
    h.update(rgba[:2*len(KEYS)])
    h.update(w.counters(len(KEYS)))
    return h.digest()


def overflow(w,layered):
    d = w.dev
    points,solid,stack = overflow_scene()
    d.inputs(points)
    base,rev = stamps()+100,stamps()
    observed = {}
    # Put all solids and one independent tint in the other partition.
    # The nearer solid blocks sheets even when collection cannot see it.
    other = solid+[Rect(1.5,B,w=2)]
    for label,fixed,moving in [('fixed',stack,other),('moving',other,stack)]:
        freeze(w,layered,base,fixed)
        original = frozen_hash(w)
        geometry(w,moving)
        w.prepare(KEYS,rev,OVERLAY)
        w.submit(layered)
        for root in (False,True):
            required = np.concatenate((rev,base))
            if root:
                required[17 if label=='moving' else 47] += 1
            w.invalidation(required)
            rgb,status = d.resolve()
            np.testing.assert_array_equal(status,np.array([0,32,0,0])+int(root))
            np.testing.assert_allclose(rgb,[np.zeros(3),B,np.multiply(A,B)*B,np.zeros(3)],
                                       rtol=0,atol=2e-5,err_msg=label)
            observed[label+('_root' if root else '_fine')] = dict(
                red=rgb[:,0].astype(float).round(6).tolist(),flags=status.tolist())
        check(frozen_hash(w)==original,'static counter plane changed')

    # Force the last layer of the moving stack to alias the first fixed
    # layer. Even malformed tint metadata must preserve both blockers.
    w.invalidation(np.concatenate((rev,base)))
    header = np.array([OVERLAY[17] | (3<<8) | ((2*STATIC[17]-1)<<10)],np.uint32)
    update = d.ctx['fn']('glNamedBufferSubData',None,C.c_uint,C.c_ssize_t,C.c_ssize_t,C.c_void_p)
    update(d.buffers[0],17*16,header.nbytes,header.ctypes.data)
    rgb,status = d.resolve()
    np.testing.assert_array_equal(rgb[:,0],[0,1,1,0])
    np.testing.assert_array_equal(status,[0,32,32,0])
    observed['alias_flags'] = status.tolist()
    return observed


def grid(d):
    # Crop within +Z so even the outermost taps hit provisioned pages.
    axis = .8*((np.arange(512)+.5)/256-1)
    x,y = np.meshgrid(axis,axis)
    d.inputs(np.column_stack((x.ravel()*4,-y.ravel()*4,np.full(x.size,4.))))
    rgb,flags = d.resolve()
    check(not flags.any(),'missing grid samples')
    return rgb,d.times()


def trial(w,layered,combined,split):
    d = w.dev
    d.programs[0] = combined
    history,_ = walk(w,layered)
    poses = np.linspace(-1.301,2.973,25)
    fixed,moving = frame(poses[12])
    geometry(w,fixed+moving)
    rev = stamps()
    w.invalidation(rev)
    w.prepare(KEYS,rev,OVERLAY)
    w.submit(layered)
    baseline,combined_time = grid(d)

    d.programs[0] = split
    base = stamps()+100
    freeze(w,layered,base,fixed)
    submitted = 0
    last = []
    for j,x in enumerate(poses):
        _,moving = frame(x)
        if j==24:
            moving = []
        keys = dirty(last,moving) if j else KEYS
        if j:
            submitted += len(keys)
        rev[list(keys)] += 1
        w.invalidation(np.concatenate((rev,base)))
        geometry(w,moving)
        w.prepare(keys,rev,OVERLAY)
        w.submit(layered)
        d.inputs([(a,.11,4.) for a in np.linspace(-3,6,193)])
        rgb,status = d.resolve()
        check(not status.any(),'missing split page',j)
        np.testing.assert_array_equal(rgb,history[j])
        if j==0:
            initial = frozen_hash(w)
        if j==12:
            result,split_time = grid(d)
            np.testing.assert_array_equal(result,baseline)
        last = moving
    check(submitted==111 and frozen_hash(w)==initial,'static data changed')
    # A missing half never produces partial light. Both resolve at the
    # same mip. Each map can veto its child or ancestor independently.
    d.inputs([(0,0,4.)])
    statuses = []
    for bad,flag in [([16,17,18,19],1),([46,47,48,49],1),([16,17,18,19,58],2),
                     ([46,47,48,49,28],2),([],0)]:
        required = np.concatenate((rev,base))
        required[bad] += 1
        w.invalidation(required)
        rgb,status = d.resolve()
        check(status[0]==flag,'invalid fallback',bad,status)
        np.testing.assert_allclose(rgb[0],np.ones(3) if flag==2 else A,atol=2e-5,rtol=0)
        statuses.append(int(status[0]))
    controls = overflow(w,layered)
    w.check_gl('split')
    return dict(static_pages=len(KEYS),static_rewrites=0,overlay_updates=submitted,
                walk_queries=25*193,grid_queries=len(baseline),exact_match=True,
                stale_flags=statuses,overflow=controls,combined_ms=combined_time,split_ms=split_time)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    scratch = REPO/'.fixture-tmp/m01'
    scratch.mkdir(parents=True,exist_ok=True)
    os.environ['TEMP'] = os.environ['TMP'] = str(scratch)
    with tempfile.TemporaryDirectory(dir=scratch) as work:
        src = compile_stages(Path(work))
        shader = build(Path(work),'page_split.slang','visibility',[0,2,3,4,5,6,7])
        w = Writer(src)
        combined = w.dev.programs[0]
        split = w.dev.ctx['program']([(0x91B9,shader)])
        result = dict(spdx='GPL-3.0-or-later',device=w.gpu,gl=w.version,
                      scope='One point source. Separate static and moving caster sets. GPU lookup only, median and p95 of 31 samples after five warmups at the same pose.',
                      glsl_sha256=hashlib.sha256(shader.encode()).hexdigest())
        for mode in range(1+int(w.layered)):
            name = 'layered' if mode else 'core'
            result[name] = trial(w,mode,combined,split)
            print('PASS',name,result[name],flush=True)
        if args.record:
            OUTPUT.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')


if __name__ == '__main__':
    main()
