# SPDX-License-Identifier: GPL-3.0-or-later
"""Paired native GL trials using the existing page writer's physical targets and Slang programs."""
import argparse
import ctypes as C
import hashlib
import itertools
import json
import os
from pathlib import Path
import subprocess
import tempfile

import numpy as np

from page_build import ALL, DEPTH, FRAMEBUFFER, I, P, U, Writer, compile_stages
from page_build_test import canonical, dirty, frame, geometry, stamps, validate
from transmission_test import REPO
from vectors import SIDE, check

HERE = Path(__file__).resolve().parent
MODES = ('reattach', 'precreated', 'layered')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def driver(tmp):
    include = os.environ.get('RENDER_GL_INCLUDE', REPO/'build-vc180-64/packages/include')
    dll = tmp/'page_fbo.dll'
    subprocess.run(['clang++','-std=c++20','-shared','-O2','-Wall','-Werror','-I',include,
                    HERE/'page_fbo.cpp','-lopengl32','-o',dll],cwd=tmp,check=True)
    lib = C.CDLL(str(dll))
    lib.submitPages.argtypes = [P,U,U,U]
    lib.submitPages.restype = C.c_double
    return lib


def attachments(w):
    # Writer owns immutable physical attachments 0..29 and whole-array target 30.
    fn = w.dev.ctx['fn']
    read = fn('glGetNamedFramebufferAttachmentParameteriv',None,U,U,U,P)
    for i,fb in enumerate(w.fbos):
        def prop(key):
            v = I()
            read(fb,DEPTH,key,C.byref(v))
            return v.value
        check(prop(0x8CD1)==w.dev.maps[0] and prop(0x8DA7)==int(i==30),'wrong attachment')
        check(i==30 or prop(0x8CD4)==i,'wrong physical layer',i)
    scratch = U()
    fn('glCreateFramebuffers',None,I,P)(1,C.byref(scratch))
    fn('glNamedFramebufferTextureLayer',None,U,U,U,I,I)(scratch,DEPTH,w.dev.maps[0],0,0)
    for name in ('Read','Draw'):
        fn('glNamedFramebuffer'+name+'Buffer',None,U,U)(scratch,0)
    check(fn('glCheckNamedFramebufferStatus',U,U,U)(scratch,FRAMEBUFFER)==0x8CD5,'scratch framebuffer')
    w.check_gl('framebuffer setup')
    return scratch.value


def batch(w,scratch):
    check(SIDE==64 and w.nsolid and w.ntint and w.keys,'expected mixed pages')
    jobs = [v for k in w.keys for v in (k,*w.address[k])]
    d = w.dev
    return (U*137)(d.maps[0],scratch,*w.fbos,*w.vaos,w.reset,w.solid,w.tint,
                   getattr(w,'clear_all',0),getattr(w,'solid_all',0),getattr(w,'tint_all',0),
                   w.publish,d.programs[0],w.nsolid,w.ntint,(d.count+31)//32,len(w.keys),*jobs)


def snapshot(w):
    table,depth,tint = w.snapshot()
    counts = w.counters()
    output = np.empty((w.dev.count,4),np.uint32)
    w.dev.read(w.dev.buffers[2],0,output.nbytes,output.ctypes.data)
    w.check_gl('resolve readback')
    check(not output[:,3].any() and np.ptp(output.view(np.float32)[:,0])>0,'trivial or invalid receivers')
    # Two independent atomics can store the same unordered pair either way.
    raw = digest(tint)
    for pair in tint.reshape(30,2,SIDE,SIDE,4):
        canonical(pair)
    return dict(pages=digest(table),depth=digest(depth),tint_sorted=digest(tint),
                counts=digest(counts),receivers=digest(output)),raw


def measure(w,submit,buf,modes):
    fn = w.dev.ctx['fn']
    orders = list(itertools.permutations(range(len(modes))))
    rounds = orders*(96//len(orders))
    queries = (U*(len(rounds)*len(modes)))()
    fn('glGenQueries',None,I,P)(len(queries),queries)
    repeats = 16
    for order in orders*3:
        for mode in order:
            check(submit(buf,mode,0,repeats)>=0,'warmup failed')
    finish = fn('glFinish',None)
    host = np.zeros((len(rounds),len(modes)))
    gpu = np.zeros_like(host)
    for index,(row,mode) in enumerate((i,m) for i,order in enumerate(rounds) for m in order):
        finish()  # Drain prior work outside each timed block.
        host[row,mode] = submit(buf,mode,queries[index],repeats)
    value = fn('glGetQueryObjectui64v',None,U,U,P)
    ns = C.c_uint64()
    for index,(row,mode) in enumerate((i,m) for i,order in enumerate(rounds) for m in order):
        value(queries[index],0x8866,C.byref(ns))
        gpu[row,mode] = ns.value/1000/repeats
    fn('glDeleteQueries',None,I,P)(len(queries),queries)
    w.check_gl('timings')
    check(host.min()>0 and gpu.min()>0,'bad timer')
    def summary(a):
        return {key:dict(p50=round(float(np.median(y)),4),p95=round(float(np.percentile(y,95)),4))
                for key,y in zip(modes,a.T)}
    return dict(cpu_us=summary(host),gl_us=summary(gpu),submissions_per_timer=repeats,
                paired_cpu_delta_vs_reattach_us=summary(host-host[:,0:1]),
                paired_gl_delta_vs_reattach_us=summary(gpu-gpu[:,0:1]))


def trial(w,submit,scratch,modes,partial,single=False):
    fixed,before = frame(-.33)
    fixed,after = frame(-.15)
    if single:
        before = [r for r in before if not r.tint]
        after = [r for r in after if not r.tint]
    keys = dirty(before,after) if partial else ALL
    check(not partial or 0<len(keys)<30,'expected sparse update')
    raw_match = {}
    poison = np.full((w.dev.count,4),0xffffffff,np.uint32)
    for mode in range(-1,len(modes)):
        # Restore the same earlier pose before every route. This also checks
        # that partial updates preserve all bytes outside the selected slots.
        rev = stamps()
        geometry(w,fixed+before)
        w.invalidation(rev)
        w.prepare(ALL,rev)
        w.submit(False)
        rev[list(keys)] += 1
        geometry(w,fixed+after)
        w.invalidation(rev)
        w.prepare(keys,rev)
        buf = batch(w,scratch)
        if mode<0:
            w.submit(False)
            w.dev.resolve()
            validate(w,fixed+after,rev)
            reference,raw_reference = snapshot(w)
        else:
            # A missing native resolve must not inherit the control's output.
            w.dev.allocate(w.dev.buffers[2],poison.nbytes,poison.ctypes.data,0x88E8)
            check(submit(buf,mode,0,1)>=0,'native call failed')
            actual,raw = snapshot(w)
            check(actual==reference,'mismatch with core writer',mode,
                  [k for k in actual if actual[k]!=reference[k]])
            raw_match[modes[mode]] = raw==raw_reference
    result = dict(pages=len(keys),core_sha256=reference,raw_tint_bytes_equal=raw_match)
    w.submit()
    w.dev.resolve()
    check(snapshot(w)[0]==reference,'automatic path disagrees with core')
    result['default'] = 'layered' if w.layered else 'precreated'
    if single:
        check(all(raw_match.values()),'single-sheet bytes mismatch')
        # Rotate only the physical framebuffer names. This is a valid GL draw
        # but must fail comparison even though the page table still matches.
        buf[2:32] = list(buf[3:32])+[buf[2]]
        check(submit(buf,1,0,1)>=0,'negative control failed')
        table,depth,_ = w.snapshot()
        check(digest(table)==reference['pages'] and digest(depth)!=reference['depth'],
              'wrong physical mapping undetected')
        result['rotated_fbos_changed_depth'] = True
    else:
        result.update(measure(w,submit,buf,modes))
        check(snapshot(w)[0]==reference,'repeated submissions changed output')
    return result


def run(tmp):
    import _ctypes
    lib = driver(tmp)
    try:
        stages = compile_stages(tmp)
        w = Writer(stages)
        scratch = attachments(w)
        modes = MODES if w.layered else MODES[:2]
        x,y = np.meshgrid(*[(np.arange(512)+.5)/256-1]*2)
        w.dev.inputs(np.column_stack((x.ravel()*4,-y.ravel()*4,np.full(x.size,4.))))
        return dict(spdx='GPL-3.0-or-later',device=w.gpu,gl=w.version,
                    glsl_sha256={k:digest(v.encode()) for k,v in stages.items()},
                    cpp_sha256=digest((HERE/'page_fbo.cpp').read_bytes()),
                    python_sha256=digest(Path(__file__).read_bytes()),
                    scope='Isolated synthetic one-light GL writer. Frozen mixed caster batch and 512x512 receivers. '
                          'No viewer, frame-rate estimate or scheduling. All modes use the same physical permutation.',
                    check='Original core Writer.submit and resolve as reference. Exact table, counts, D32F, '
                          'receiver bytes and sorted RGBA16 pairs. Raw atomic pair order tracked separately.',
                    timing='96 rounds per workload, balanced permutations after three warmup cycles. Percentiles '
                           'of per-submission block means. Native CPU and GL_TIME_ELAPSED cover reset, clear, '
                           'opaque, tint, publish, resolve and barriers. Setup, uploads, glFinish before each '
                           'block, polling and validation excluded. Repeated resident inputs.',
                    single_sheet_control=trial(w,lib.submitPages,scratch,modes,False,True),
                    full=trial(w,lib.submitPages,scratch,modes,False),
                    dirty=trial(w,lib.submitPages,scratch,modes,True))
    finally:
        _ctypes.FreeLibrary(lib._handle)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    root = REPO/'.fixture-tmp/m01/page-fbo'
    root.mkdir(exist_ok=True,parents=True)
    os.environ['TEMP'] = os.environ['TMP'] = str(root)
    with tempfile.TemporaryDirectory(dir=root) as work:
        output = json.dumps(run(Path(work)),indent=2,allow_nan=False)+'\n'
    if args.record:
        (HERE.parent/'evidence/page-fbo.json').write_text(output,encoding='utf-8',newline='\n')
    print(output)
