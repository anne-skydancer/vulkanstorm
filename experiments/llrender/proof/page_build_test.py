# SPDX-License-Identifier: GPL-3.0-or-later
"""Offscreen virtual shadow update controls. Run from the checkout root."""
from dataclasses import dataclass
import argparse
import ctypes as C
import hashlib
import json
import math
import os
from pathlib import Path
import tempfile
import time

import numpy as np

from page_build import ALL, FIRST, Writer, compile_stages
from page_updates import Scheduler, demand, scene as slabs
from residency import Page, overlaps
from sheet_geometry import sheet_stream, transmission
from transmission_test import REPO
from vectors import BASIS, LAYERS, REV, SIDE, check

OUTPUT = Path(__file__).resolve().parents[1]/'evidence/page-build.json'
LIGHT = (-16.,)*3+(16.,)*3
KEYS = [Page((REV[0],1),k//4,2,k%2,(k//2)%2) for k in range(24)]
KEYS.extend(Page((REV[0],1),k,1,0,0) for k in range(6))
A,B = (.6,.35,.8),(.2,.8,.4)


@dataclass(frozen=True)
class Rect:
    z: float
    tint: tuple = ()
    x: float = 0.
    y: float = 0.
    w: float = 1.
    h: float = 1.

    def bounds(self):
        return (self.x-self.w,self.y-self.h,self.z,self.x+self.w,self.y+self.h,self.z)

    def mesh(self):
        l,b,z,r,t,_ = self.bounds()
        color = self.tint or (0,0,0)
        return [[x,y,z,*color] for x,y in [(l,b),(r,b),(r,t),(l,b),(r,t),(l,t)]]


def geometry(w, scene):
    # Each rectangle here denotes a distinct authored surface.
    solid = [v for item in scene if not item.tint for v in item.mesh()]
    w.geometry(solid,sheet_stream((key,item.mesh()) for key,item in enumerate(scene) if item.tint))


def stamps():
    return np.full(30,REV[2],np.uint32)


def frame(x):
    # A moving articulated silhouette, an offset translucent attachment and
    # a stationary scrim. This is a geometry control, not an avatar benchmark.
    fixed = [Rect(.953,A,w=2.24,h=1.617),Rect(4.01,x=-1.38,y=-.73,w=.382,h=1.79)]
    shift = .23*math.sin(3*x)
    moving = [Rect(2.07,x=x,y=.048,w=.193,h=.48),
              Rect(2.053,x=x,y=.694,w=.144,h=.146),
              Rect(2.035,x=x+.283,y=.245+shift,w=.201,h=.064),
              Rect(2.087,x=x-.11+shift*.2,y=-.775,w=.075,h=.363),
              Rect(2.062,x=x+.11-shift*.2,y=-.775,w=.075,h=.363),
              Rect(2.131,B,x=x-.238,y=-.081,w=.336,h=.52)]
    return fixed,moving


def exhaustive(before,after):
    bounds = [r.bounds() for r in before+after]
    return tuple(k for k,page in enumerate(KEYS)
                 if any(overlaps(page,LIGHT,b,2,SIDE) for b in bounds))


def dirty(before,after):
    # One conservative object envelope for the old and new pose. A root
    # with a two-texel guard encloses all its guarded children. This can
    # retain extra pages for a long step, but cannot omit either footprint.
    if not (before or after):
        return ()
    axes = list(zip(*(r.bounds() for r in before+after)))
    box = tuple(map(min,axes[:3]))+tuple(map(max,axes[3:]))
    roots = tuple(k for k in range(24,30) if overlaps(KEYS[k],LIGHT,box,2,SIDE))
    return tuple(k for r in roots for k in range((r-24)*4,(r-23)*4)
                 if overlaps(KEYS[k],LIGHT,box,2,SIDE))+roots


def ray_grids():
    # Construct the texel-centre rays from the independent CPU basis.
    y,x = np.mgrid[:SIDE,:SIDE]
    for page in KEYS:
        u = 2*(x+.5+SIDE*page.x)/(page.dim*SIDE)-1
        v = 2*(y+.5+SIDE*page.y)/(page.dim*SIDE)-1
        f,r,t = BASIS[page.face]
        ray = f+u[...,None]*np.array(r)+v[...,None]*np.array(t)
        yield ray[:,:,0],ray[:,:,1],ray[:,:,2]


RAYS = tuple(ray_grids())


def analytic(scene,k,subpixel_bits):
    x,y,z = RAYS[k]
    depth = np.full((SIDE,SIDE),16.)
    stack = np.ones((2,SIDE,SIDE,4))
    count = np.zeros_like(depth,dtype=int)
    snapped = 0
    # Opaque depths first. Axial distance is the ray parameter here.
    for rect in sorted(scene,key=lambda r:(bool(r.tint),r.z)):
        l,b,d,r,t,_ = rect.bounds()
        axial = d/z
        coverage = (x*axial>=l)&(x*axial<r)&(y*axial>=b)&(y*axial<t)
        if KEYS[k].face==4:
            # On +Z the projected rectangle stays axis aligned. Round its
            # endpoints to the device subpixel lattice before edge ownership.
            scale = SIDE*KEYS[k].dim*(1<<subpixel_bits)/2
            left,bottom,right,top = np.rint(np.array([l,b,r,t])*scale/d)/scale
            # +Z projects -Y into the window's vertical axis.
            exact = (x>=left)&(x<right)&(y>bottom)&(y<=top)
            snapped += int(np.count_nonzero(coverage!=exact))
            coverage = exact
        hit = (axial>=.05)&(axial<depth)&coverage
        if not rect.tint:
            depth[hit] = axial[hit]
        elif hit.any():
            for i in [0,1]:
                sel = hit & (count==i)
                stack[i,sel,:3] = rect.tint
                stack[i,sel,3] = axial[sel]/16
            count[hit] += 1
    return .05*(16.-depth)/(15.95*depth),stack,count,snapped


def canonical(pair):
    # Equal quantized depths still need a deterministic colour order.
    a,b = pair
    swap = a[:,:,3] > b[:,:,3]
    same = a[:,:,3] == b[:,:,3]
    for channel in range(3):
        swap |= same & (a[:,:,channel]>b[:,:,channel])
        same &= a[:,:,channel]==b[:,:,channel]
    a[swap],b[swap] = b[swap],a[swap]
    return pair


def validate(w,scene,rev,keys=ALL):
    table,depth,layers = w.snapshot()
    counters = w.counters() if w.ntint else None
    peak = mm = 0.
    codes = snapped = 0
    for k in keys:
        d,s,hits,changed = analytic(scene,k,w.subpixel_bits)
        count = min(3,int(hits.max()))
        if counters is not None:
            np.testing.assert_array_equal(counters[LAYERS[k]],hits,err_msg=f'page {k} counts')
        snapped += changed
        header = table[k]
        encoded = int(header[0])
        check((encoded&255)==LAYERS[k] and (encoded>>8)&3==count,'header',k,header,count)
        check(tuple(header[1:])==(*REV[:2],rev[k]),'wrong owner or epoch',k,header)
        actual = depth[LAYERS[k]].astype(float)
        error = abs(actual-d)
        peak = max(peak,float(error.max()))
        mm = max(mm,float(abs(.8/(actual*15.95+.05)-.8/(d*15.95+.05)).max()*1000))
        # Side faces have affine reversed depth as a function of ray.z.
        # Bound interpolation by half a subpixel along that slope, with
        # the original 1e-7 absolute allowance for flat faces.
        slope = (d+.05/15.95)/abs(RAYS[k][2]) if KEYS[k].face<4 else 0.
        limit = 1e-7 + slope/(SIDE*KEYS[k].dim*(1<<w.subpixel_bits))
        check(np.all(error<=limit),'depth mismatch',k,float((error-limit).max()))
        if count:
            check(encoded>>10==FIRST[k],'sheet address')
            raw = layers[FIRST[k]:FIRST[k]+2].astype(int)
            # Atomic order is arbitrary. Each layer retains its own depth.
            ref = np.rint(s*65535).astype(int)
            # The first two writes on an overloaded texel are unordered and
            # unusable. Every complete stack on the same page still matters.
            error = abs(canonical(raw)-canonical(ref))
            error[:,hits>2] = 0
            codes = max(codes,int(error.max()))
        check(codes<=1,'tile mismatch',k,codes)
    return peak,codes,snapped,mm


def digest(w):
    # Exact comparison against a complete GPU redraw, independent of the
    # analytic raster precision bound. Canonicalize atomic insertion order.
    pages,z,rgba = w.snapshot()
    h = hashlib.sha256()
    h.update(pages)
    h.update(z)
    for word in pages[:,0].tolist():
        count = (word>>8)&3
        check(count<3,'overflow in exact comparison')
        if count:
            first = word>>10
            h.update(canonical(rgba[first:first+2])[:count])
    return h.hexdigest()


def receivers(w,layered,rev):
    d = w.dev
    geometry(w,[Rect(4)])
    w.submit(layered)
    points = [(0,0,4),(.75,0,4)]
    d.inputs(points,plane_xy=(2,0))
    control,flags = d.resolve()
    check(not flags.any() and control[0,0]==1 and abs(control[1,0]-.5)<1e-6,
          'off-axis control',control)
    d.inputs(points)
    rgb,flags = d.resolve()
    check(not flags.any() and (rgb==1).all(),'off-axis acne',rgb)
    d.inputs([(0,0,4)],plane_xy=(1,0))
    grazing,flags = d.resolve()
    check(flags[0]==16 and np.isfinite(grazing).all(),'grazing fallback')
    # z=4+0.4*x crosses the -X/+Z edge. Every self sample must be
    # visible. Moving the blocker 5 mm towards the lamp must block all.
    points = [(x,.11,4+.4*x) for x in np.linspace(-4,3,257)]
    d.inputs(points,plane_xy=(-.4/1.4,0))
    for gap in [0,.005]:
        quad = [[x,y,4+.4*x-gap,0,0,0] for x,y,*_ in Rect(4,w=7,h=3).mesh()]
        w.geometry(quad,[])
        w.submit(layered)
        for coarse in [False,True]:
            expected = rev.copy()
            if coarse:
                expected[:24] += 1
            w.invalidation(expected)
            rgb,flags = d.resolve()
            check((flags==int(coarse)).all() and np.max(abs(rgb-(gap==0)))<1e-6,
                  'tilted receiver',gap,coarse,np.unique(flags),float(rgb.min()),float(rgb.max()))
    w.invalidation(rev)
    return dict(spherical_off_axis=float(control[1,0]),plane_off_axis=1.,
                tilted_receivers_per_level=len(points),levels=2,blocker_gap_mm=5,grazing_flag=16)


def overflow_scene():
    # All four footprints share child 17 and root 28. From left to right
    # the receiver sees a solid behind three sheets, open overflow, a
    # complete pair and an unrelated solid in front of every sheet.
    points = [(x,2.,8.) for x in (1.25,3.,4.75,6.5)]
    solid = [Rect(6,x=.9375,y=1.5,w=.52),Rect(1,x=.8125,y=.25,w=.09)]
    stack = [Rect(2,A,w=2),Rect(3,B,w=3),Rect(4,A,x=1.,y=1.,w=1.)]
    return points,solid,stack


def overflow_control(w,layered,rev):
    points,solid,stack = overflow_scene()
    d = w.dev
    d.inputs(points)
    observed = {}
    for order in (stack,stack[::-1]):
        geometry(w,solid+order)
        w.submit(layered)
        validate(w,solid+order,rev)
        for root in (False,True):
            required = rev.copy()
            if root:
                required[17] += 1
            w.invalidation(required)
            rgb,status = d.resolve()
            np.testing.assert_allclose(rgb,[np.zeros(3),np.ones(3),np.multiply(A,B),np.zeros(3)],
                                       rtol=0,atol=2e-5,err_msg='solid depth lost on overflow')
            np.testing.assert_array_equal(status,np.array([0,32,0,0])+int(root))
            observed['root' if root else 'fine'] = dict(
                red=rgb[:,0].astype(float).round(6).tolist(),flags=status.tolist())
    w.invalidation(rev)
    # An opaque-only submission deliberately skips counter reset.
    geometry(w,solid)
    w.submit(layered)
    rgb,status = d.resolve()
    check(not status.any(),'opaque reuse read obsolete counters')
    np.testing.assert_array_equal(rgb[:,0],[0,1,1,0])
    return observed


def flipped_control(w,layered,rev):
    tint = transmission(alpha=.5,k=.5,colour=(.25,.5,1.))
    pane,other = Rect(2,tint),Rect(3,B)
    key = ('shade',1,'silk')
    d = w.dev
    d.inputs([(0,0,z) for z in (1,2.5,4)])
    result = {}
    for label,back,extra in [('flipped',key,[other]),('distinct',('shade',2,'silk'),[])]:
        rows = sheet_stream([(key,pane.mesh()),*((i,r.mesh()) for i,r in enumerate(extra)),
                             (back,reversed(pane.mesh()))])
        w.geometry([],rows)
        w.submit(layered)
        rgb,status = d.resolve()
        check(not status.any(),label,'excess layers')
        product = np.multiply(tint,B if extra else tint)
        np.testing.assert_allclose(rgb,[np.ones(3),tint if extra else product,product],rtol=0,atol=2e-5)
        validate(w,[pane,other if extra else pane],rev)
        result[label] = rgb[:,0].astype(float).round(6).tolist()
    return result


def controls(w,layered):
    d = w.dev
    rev = stamps()
    w.invalidation(rev)
    w.prepare(ALL,rev)
    report = dict(planes=receivers(w,layered,rev))
    report['solid_overflow'] = overflow_control(w,layered,rev)
    report['surface_identity'] = flipped_control(w,layered,rev)
    d.inputs([(0,0,z) for z in [1,3,4,6]])
    pane,curtain,wall = Rect(2,A),Rect(5,B),Rect(4)
    one = np.ones(3)
    for name,scene,ref in [
        ('two_sheets',[pane,curtain],[one,A,A,np.multiply(A,B)]),
        ('reversed',[curtain,pane],[one,A,A,np.multiply(A,B)]),
        ('coplanar',[Rect(2,B),pane],[one]+[np.multiply(A,B)]*3),
        ('wall',[pane,curtain,wall],[one,A,A,np.zeros(3)]),
        ('hidden_overflow',[pane,wall,curtain,Rect(7,A)],[one,A,A,np.zeros(3)]),
        ('opaque_only',[wall],[one,one,one,np.zeros(3)]),
        ('removed',[],[one]*4)]:
        geometry(w,scene)
        w.submit(layered)
        rgb,status = d.resolve()
        check(not status.any(),name,status)
        np.testing.assert_allclose(rgb,ref,rtol=0,atol=2e-5,err_msg=name)
        validate(w,scene,rev)
        report[name] = rgb[:,0].astype(float).round(6).tolist()
    # Third sheet covers a fine texel and misses the coarser centres.
    # One overloaded tap may lose only 1/9 of this kernel's tint.
    d.inputs([(.046875,-.046875,6)])
    for name,third,lost in [('fine_overflow',Rect(3,A,.0234375,-.0234375,.008,.008),1/9),
                             ('both_overflow',Rect(3,A),1),('recovered',None,0)]:
        scene = [pane,curtain]+([third] if third else [])
        geometry(w,scene)
        w.submit(layered)
        rgb,status = d.resolve()
        check(status[0]==(32 if lost else 0),name,status)
        np.testing.assert_allclose(rgb[0],lost+(1-lost)*np.multiply(A,B),rtol=0,atol=2e-5)
        validate(w,scene,rev)
        report[name] = dict(flag=int(status[0]),red=round(float(rgb[0,0]),6))
    # Half of the kernel at the page boundary is occluded. A shade
    # on either side of the leaf must produce the same attenuated edge
    # on the distant wall, even when only the open rays store a sheet.
    leaf = Rect(2,x=-1,w=1,h=2)
    d.inputs([(x,0,6) for x in (-.375,0,.375)])
    for z in [1,3]:
        scene = [leaf,Rect(z,A,w=z,h=z)]
        geometry(w,scene)
        w.submit(layered)
        rgb,status = d.resolve()
        check(not status.any(),'missing leaf',status)
        np.testing.assert_allclose(rgb,[np.zeros(3),np.multiply(A,.5),A],rtol=0,atol=2e-5)
        validate(w,scene,rev)
        report['leaf_shade_z'+str(z)] = rgb[:,0].astype(float).round(6).tolist()
    return report


def scheduled(w,layered,wall):
    # One physical pool. Six roots leave one slot for the two requested
    # fine pages. Map the model's light to this fixture's sole GPU light.
    def index(p):
        return 24+p.face if p.dim==1 else 4*p.face+2*p.y+p.x

    cache = Scheduler(7)
    rev = stamps()+(400 if wall else 200)
    previous = {}
    seen = set()
    reused = submitted = 0
    quality = np.zeros(3,int)
    for tick in range(1,26):
        x = 1.85+.15*(tick-1)
        snap = slabs(tick,distance=x,wall=wall)
        cache.advance(snap)
        points = [(x,s,s) for s in (-.20,.20)]
        requests = demand([((100,1),p) for p in points])
        # Deliberately decline the *first* draw when its cost exceeds
        # the allowance. Neither the old child nor old root is usable.
        stats,samples = cache.schedule(requests,7 if tick==1 else 2,2 if tick==9 else 32)
        current = {index(p):job.token for p,job in cache.jobs.items()}
        changed = sorted(k for k in previous.keys()|current.keys() if previous.get(k)!=current.get(k))
        rev[changed] += 1
        slots = {k:current[k][1] for k in changed if k in current}
        check(len(slots)==stats['submitted'],'submission mismatch')
        submitted += len(slots)
        reused += len(seen.intersection(slots.values()))
        seen.update(slots.values())
        # Project the fronts of the scheduler's slabs along +X. Keep
        # the moving receiver on its own opaque face.
        def surface(distance,tint=()):
            return [[z,y,u,*rgb] for u,y,z,*rgb in Rect(distance,tint,w=.35,h=.35).mesh()]
        w.geometry(surface(x)+(surface(1.) if wall else []),surface(.75,A))
        w.invalidation(rev)
        w.prepare(slots,rev,slots)
        w.submit(layered)
        w.dev.inputs(points,plane_xy=(1,0))
        rgb,status = w.dev.resolve()
        for i,p in enumerate(requests):
            expected = 2 if samples[p] is None else int(index(p) not in current)
            check(status[i]==expected,'policy vs GPU',tick,i,status,expected)
            expected_rgb = np.ones(3) if expected==2 else (np.zeros(3) if wall else A)
            np.testing.assert_allclose(rgb[i],expected_rgb,atol=2e-5,rtol=0,err_msg=f'pose {tick}')
            quality[expected] += 1
        previous = current
    check(len(seen)==7 and reused>0 and tuple(quality)==(24,24,2),'pool coverage',quality)
    return dict(physical_slots=len(seen),submitted=submitted,recycled=reused,
                fine=int(quality[0]),coarse=int(quality[1]),missing=int(quality[2]))


def walk(w,layered):
    rev = stamps()
    d = w.dev
    counts,roots = [],[]
    worst,lsb,snapped,mm = 0.,0,0,0.
    sides = set()
    history = []
    last = []
    # Cross the +Z midline and +Z/+X face boundary, then remove the caster.
    for j,x in enumerate(np.linspace(-1.301,2.973,25)):
        fixed,moving = frame(x)
        if j==24:
            moving = []
        scene = fixed+moving
        if j%2:
            scene.reverse()
        geometry(w,scene)
        keys = dirty(last,moving) if j else ALL
        if j:
            check(keys==exhaustive(last,moving),'unexpected envelope coverage',j,keys)
            counts.append(len(keys))
            sides.update(KEYS[k].face for k in keys)
            roots.append(sum(k>=24 for k in keys))
        old = rev.copy()
        rev[list(keys)] += 1
        w.invalidation(rev)
        if j==1:
            # At the old centre neither an old fine tile nor old root is
            # usable. Even a late completion must keep its original stamp.
            d.inputs([((last[0].x)*2,0,4.14)])
            for pending,epoch,flag in [((),old,2),(keys,old,2),([k for k in keys if k>=24],rev,1)]:
                w.prepare(pending,epoch)
                w.submit(layered)
                _,status = d.resolve()
                check(status[0]==flag,'stale read',status,flag)
        w.prepare(keys,rev)
        w.submit(layered)
        receivers = [(a,.11,4.) for a in np.linspace(-3,6,193)]
        d.inputs(receivers)
        rgb,status = d.resolve()
        check(not status.any(),'missing after update',j,status.max())
        a,b,c,m = validate(w,scene,rev)
        snapped += c
        mm = max(mm,m)
        worst,lsb = max(a,worst),max(b,lsb)
        partial = digest(w)
        w.prepare(ALL,rev)
        w.submit(layered)
        full,quality = d.resolve()
        check(not quality.any() and digest(w)==partial,'partial/full tile mismatch',j)
        np.testing.assert_array_equal(full,rgb)
        history.append(rgb)
        last = moving
    check(sides.issuperset([0,4]) and np.ptp(np.array(history)[:,:,0],axis=0).max()>.4,'movement')
    return np.array(history),dict(frames=len(history),updated_after_warmup=sum(counts),
        full_rebuild_pages=30*len(counts),roots=sum(roots),min_pages=min(counts),max_pages=max(counts),
        faces=sorted(sides),peak_depth_error=worst,peak_axial_mm=round(mm,6),
        snapped_coverage_changes=snapped,max_sheet_codes=lsb,stale_control=[2,2,1,0])


def measure(w, layered, label, with_receivers):
    """Time one light. Reuse receiver storage. Read the timers only at the end."""
    d = w.dev
    fn = d.ctx['fn']
    elapsed = 0x88BF
    begin = fn('glBeginQuery',None,C.c_uint,C.c_uint)
    end = fn('glEndQuery',None,C.c_uint)
    value = fn('glGetQueryObjectui64v',None,C.c_uint,C.c_uint,C.c_void_p)
    ids = (C.c_uint*72)()
    fn('glGenQueries',None,C.c_int,C.c_void_p)(len(ids),ids)
    submit,prepare,sizes = [],[],[]
    rev = stamps()
    d.use(d.programs[0])
    def dispatch():
        w.submit(layered)
        if with_receivers:
            d.use(d.programs[0])
            d.dispatch((d.count+31)//32,1,1)
            d.barrier(0x2000)
    # First warm-up walk compiles the work paths and faults in storage.
    for cycle in range(4):
        previous = []
        for j,x in enumerate(np.linspace(-1.301,2.973,25)):
            t0 = time.perf_counter_ns()
            if label!='cached' or not j:
                fixed,moving = frame(x)
                if j==24:
                    moving = []
                scene = fixed+moving
                if label=='opaque':
                    scene = [r for r in scene if not r.tint]
                geometry(w,scene)
                keys = dirty(previous,moving) if j and label=='dirty' else ALL
                previous = moving
                rev[list(keys)] += 1
                w.invalidation(rev)
            else:
                keys = ()
            w.prepare(keys,rev)
            t1 = time.perf_counter_ns()
            if cycle and j:
                prepare.append((t1-t0)*1e-6)
                sizes.append(len(keys))
                begin(elapsed,ids[len(submit)])
                start = time.perf_counter_ns()
                dispatch()
                submit.append((time.perf_counter_ns()-start)*1e-6)
                end(elapsed)
            else:
                dispatch()
    times = []
    ns = C.c_uint64()
    for timer in ids:
        value(timer,0x8866,C.byref(ns))
        times.append(ns.value*1e-6)
    fn('glDeleteQueries',None,C.c_int,C.c_void_p)(len(ids),ids)
    w.check_gl('timings')
    check(len(submit)==len(ids) and min(times)>0,'incomplete timings')
    def percentiles(data):
        return np.round(np.percentile(data,[50,95]),6).tolist()
    return dict(pages_per_walk=sum(sizes)//3,gl_ms=percentiles(times),
                python_prepare_upload_ms=percentiles(prepare),python_submit_ms=percentiles(submit))


def planning():
    poses = [frame(x)[1] for x in np.linspace(-1.301,2.973,25)]
    poses[-1] = []
    stats = {}
    for plan in [exhaustive,dirty]:
        samples = []
        for i in range(11):
            start = time.perf_counter_ns()
            counts = sum(len(plan(a,b)) for a,b in zip(poses,poses[1:]))
            if i:
                samples.append((time.perf_counter_ns()-start)/24e6)
            check(counts==111,'unexpected walk coverage')
        stats[plan.__name__] = round(float(np.median(samples)),6)
    return stats


def bench(w, layered):
    axis = (np.arange(512)+.5)/256-1
    x,y = np.meshgrid(axis,axis)
    w.dev.inputs(np.column_stack((x.ravel()*4,-y.ravel()*4,np.full(x.size,4.))))
    return {key:measure(w,layered,label,receivers) for key,label,receivers in [
        ('opaque_build','opaque',False),('full_build','full',False),
        ('dirty_build','dirty',False),('cached_resolve','cached',True),
        ('full_with_resolve','full',True),('dirty_with_resolve','dirty',True)]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    scratch = REPO/'.fixture-tmp/m01'
    scratch.mkdir(parents=True,exist_ok=True)
    os.environ['TEMP'] = os.environ['TMP'] = str(scratch)
    with tempfile.TemporaryDirectory(dir=scratch) as work:
        src = compile_stages(Path(work))
        w = Writer(src)
        result = dict(spdx='GPL-3.0-or-later',device=w.gpu,gl=w.version,
                      subpixel_bits=w.subpixel_bits,layered_supported=w.layered,
                      glsl_sha256={k:hashlib.sha256(v.encode()).hexdigest() for k,v in src.items()},
                      scope='Synthetic one-light point-shadow test, 128x128 faces. No viewer or diagnostic readback in timings.',
                      timing='Median and p95. Three 24-step walks after warm-up. GL_TIME_ELAPSED excludes uploads. Host includes Python and driver time. Cached resolve holds first pose.',
                      receiver_count=512**2,python_plan_ms_per_step=planning())
        for mode in range(1+int(w.layered)):
            name = 'layered' if mode else 'core'
            cases = controls(w,mode)
            cases['scheduled'] = scheduled(w,mode,False)
            cases['scheduled_wall'] = scheduled(w,mode,True)
            history,checks = walk(w,mode)
            if not mode:
                reference = history
                result.update(controls=cases,walk=checks)
            else:
                np.testing.assert_array_equal(history,reference)
                check(cases==result['controls'] and checks==result['walk'],'submission paths disagree')
            print('PASS',name,'layer order, overflow, motion, stale rejection and full rebuild',flush=True)
            result[name] = bench(w,mode)
            for item,row in result[name].items():
                print(name,item,row['gl_ms'],row['python_submit_ms'],flush=True)
        if args.record:
            OUTPUT.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')


if __name__ == '__main__':
    main()
