# SPDX-License-Identifier: GPL-3.0-or-later
"""Cost of 60 independently placed M1 pose copies in a recorded lamp census."""
import argparse
import _ctypes
from collections import defaultdict
import ctypes as C
import itertools
import json
import math
import subprocess
from pathlib import Path
import tempfile
from types import SimpleNamespace

import triangle_repetition as rpt
import caster_reach as reach
import coverage_person as body
import numpy as np
from replay import require, sha
from room_gpu import (Renderer, FRAMEBUFFER, DEPTH, DEPTH_TEST, COLOUR, U, I, P, S, B,
                      UINT, VERTICES, INDICES, COMMANDS, INSTANCES, FRAME, ELAPSED)

tr, vr = rpt.tr, rpt.vr
SIDE, SAMPLES = 544, 8
FAMILIES = ('point','wide','narrow')
CORNERS = np.array(list(itertools.product((-1,1), repeat=3)))
HEADER = tr.REPO/'indra/newview/llproxygeometry.h'
ADAPTER = Path(__file__).with_name('crowd_selection.cpp')
PATCH_LIMIT = 48


def compact(v,t):
    used, remap = np.unique(t.ravel(), return_inverse=True)
    return v[used], remap.reshape(-1,3).astype('u4')


def attachments(lib,parts,xyz):
    # M1 has no attachment-point traversal order. Use the recorded part
    # order, a warm recipe cache and the native patch cap instead.
    vertices, triangles = [], []
    count = 0
    for p,start,kind in parts:
        if kind=='body' or p.material.base[3]==0:
            continue
        indices = np.ascontiguousarray(p.indices,'u4')
        bind = np.ascontiguousarray(p.vertices['position'],'f4')
        selected = np.empty(4*14,'u2')
        t = np.empty((4*24,3),'u4')
        n = lib.selectShell(len(bind),bind.ctypes.data,indices.size,indices.ctypes.data,
                            selected.ctypes.data,t.ctypes.data)
        require(0<n<=4 and t[:24*n].max()<14*n and selected[:n*14].max()<len(bind),
                'invalid native selection')
        if count+n>PATCH_LIMIT:
            continue
        vertices.append(xyz[start+selected[:n*14].astype(int)])
        triangles.append(t[:24*n]+np.uint32(count*14))
        count+=n
        if count==PATCH_LIMIT:
            break
    require(count==PATCH_LIMIT,'incomplete shell load')
    return np.vstack(vertices),np.vstack(triangles)


def templates(folder,lib):
    prior = json.loads(rpt.TARGET.read_bytes())['poses']
    poses, heights = [], []
    for (tick,key,bounds,_),row in zip(tr.st.assignments(folder),prior,strict=True):
        parts = []
        xyz,indices,nz,coverage,digest = tr.st.geometry(folder,tick,key,bounds,
            on_part=lambda p,i,k: parts.append((p,i,k)))
        require(tick==row['tick'] and digest==row['geometry_sha256'] and
                coverage['complete_linked_geometry'],'changed avatar geometry')
        centre = .5*(np.asarray(bounds[:3])+bounds[3:])
        scene = SimpleNamespace(centre=centre,tick=tick,key=key,v=(xyz-centre).astype('f4'),
                                indices=indices[nz].astype('u4'))
        fitted, extra = attachments(lib,parts,scene.v)
        v,t,_ = body.person(folder,tick,key,centre)
        require(len(t)==3720 and len(v)==1910,'unexpected body')
        poses.append(dict(body=(v,t), proxy=(np.vstack((v,fitted)),
                         np.vstack((t,extra+np.uint32(len(v))))),
                         full=compact(scene.v,scene.indices)))
        heights.append(float(poses[-1]['full'][0][:,2].min()))
        print('pose',tick,{name:len(tri) for name,(_,tri) in poses[-1].items()},flush=True)
    require(len(poses)==6 and tick==17,'unexpected pose series')
    return poses, heights, centre, vr.sample(folder/'packets'/'17.m1')


def inputs(folder):
    with tempfile.TemporaryDirectory(dir=tr.REPO/'.fixture-tmp/m01') as tmp:
        path=Path(tmp)/'selection.dll'
        subprocess.run(['g++','-std=c++20','-O2','-Wall','-Wextra','-Werror','-static',
                        '-I',HEADER.parent,'-shared',ADAPTER,'-o',path],cwd=tmp,check=True)
        lib=C.CDLL(str(path))
        try:
            lib.selectShell.argtypes = [U,P,U,P,P,P]
            lib.selectShell.restype = U
            return templates(folder,lib)
        finally:
            _ctypes.FreeLibrary(lib._handle)


def place(poses,heights,origin,camera):
    # Keep one local copy at each of ten independent positions per pose.
    # Centre the invented floor on the final recorded follow target.
    crowd = []
    for i in range(60):
        k = i%6
        yaw = i*math.pi*(3-math.sqrt(5))
        c,s = math.cos(yaw),math.sin(yaw)
        rotation = np.array([[c,s,0],[-s,c,0],[0,0,1]])
        shift = origin-camera+np.array([(i%10-4.5)*1.25,(i//10-2.5)*1.25,heights[-1]-heights[k]])
        # All variants use the exact same candidate jobs and resolve bounds.
        # Enclose every referenced vertex, including all simplified variants.
        bounds = []
        for v,_ in poses[k].values():
            p = (v@rotation+shift).astype('f4')
            bounds.append((p.min(axis=0),p.max(axis=0)))
        lo = np.min([a for a,b in bounds],axis=0).astype(float)-.002
        hi = np.max([b for a,b in bounds],axis=0).astype(float)+.002
        crowd.append(SimpleNamespace(k=k,rotation=rotation,shift=shift,
                                     centre=(lo+hi)*.5,half=(hi-lo)*.5))
    return crowd


def support(face,side,people):
    # Positive axial depth makes the projected extrema occur at corners.
    # A near-plane crossing grants the entire face. Include two texels of
    # padding for snapping and conversion to single precision.
    q = np.vstack([p.centre+CORNERS*p.half for p in people])
    x,y,z = face[1:,:3].astype(float) @ (q-face[0,:3]).T
    if z.min()<=face[0,3]:
        return (0,0,side,side)
    uv = (np.column_stack((x,y))/z[:,None]+1)*(.5*side)
    a,b = np.maximum(0,np.floor(uv.min(0))-2),np.minimum(side,np.ceil(uv.max(0))+2)
    require((b>a).all(),'empty projected support')
    return tuple(map(int,(*a,*(b-a))))


def layout(crowd,census):
    accepted = vr.point_sets(census.lamps,census.eye,set(),set())[1]
    pages = []
    for j,lamp in enumerate(census.lamps):
        if lamp.spot:
            if not lamp.nearby or math.dist(lamp.position,census.eye)-lamp.radius>vr.REACH:
                continue
        elif lamp.key not in accepted:
            continue
        family,origin,_,d,beam,basis = reach.geometry(lamp)
        # Match the viewer's cube handedness. A positive sideways face
        # points to the right, with its own local right facing backward.
        axis = np.asarray(basis[0][0])
        pos = np.asarray(origin)-census.eye
        # The proxy retains the 16-pixel guard on narrow projectors too.
        side = SIDE
        tx,ty = (np.array(beam[3:5]) if family=='narrow' else np.ones(2))*(SIDE/vr.CORE)
        near = d+.01 if family=='narrow' else max(.05,d+.01)
        far = 1.5*lamp.radius+d
        for front,right,up in basis:
            f,r,u = np.asarray((front,right,up))
            if np.dot(f,basis[0][1])>.999: r=-axis
            if np.dot(f,basis[0][2])>.999: u=-axis
            members = [i for i,p in enumerate(crowd)
                       if vr.overlaps(p.centre-pos,p.half,f,r,u,tx,ty,near,far)]
            if not members:
                continue
            require(far>near,'bad lamp range')
            face = np.asarray([(*pos,near),(*(r/tx),0),(*(u/ty),0),(*f,far)],'f4')
            rect = support(face,side,[crowd[i] for i in members])
            pages.append(SimpleNamespace(lamp=j,family=family,face=face,side=side,
                                         members=members,rect=rect))
    pages.sort(key=lambda p:FAMILIES.index(p.family))
    require({i for p in pages for i in p.members}==set(range(len(crowd))),'omitted wearer')
    stats = {}
    for family in (*FAMILIES,'all'):
        selected = [p for p in pages if family=='all' or p.family==family]
        require(selected,'missing '+family)
        stats[family] = dict(lamps=len({p.lamp for p in selected}),faces=len(selected),
            wearer_faces=sum(len(p.members) for p in selected),
            pixels=sum(p.side**2 for p in selected),
            support_pixels=sum(p.rect[2]*p.rect[3] for p in selected))
    return pages,stats


def pack(poses,crowd,pages,name):
    # Distinct position streams. Only local indices are reused between
    # clones, so even identical poses have different post-transform vertices.
    vertices,indices,bases,sizes = [],[],[],[]
    starts = {}
    nv = ni = 0
    for i,p in enumerate(crowd):
        key = (p.k,'full' if name=='hybrid' and i==25 else 'proxy' if name=='hybrid' else name)
        v,t = poses[key[0]][key[1]]
        if key not in starts:
            starts[key]=ni
            indices.append(t)
            ni+=t.size
        vertices.append((v@p.rotation+p.shift).astype('f4'))
        bases.append((t.size,1,starts[key],nv))
        sizes.append(len(t))
        nv+=len(v)
    commands = []
    for j,page in enumerate(pages):
        page.offset=len(commands)*20
        commands.extend((*bases[i],j) for i in page.members)
    v,t,cmd = np.vstack(vertices),np.vstack(indices),np.array(commands,'u4')
    require(v.dtype==np.float32 and t.dtype==np.uint32 and np.isfinite(v).all() and
            len(cmd)==sum(len(p.members) for p in pages),'invalid draw streams')
    unculled = np.array([(*base,j) for j in range(len(pages)) for base in bases],'u4')
    return v,t,cmd,sizes,unculled


def shaders():
    with tempfile.TemporaryDirectory(dir=tr.REPO/'.fixture-tmp/m01') as tmp:
        src = {entry:tr.build(Path(tmp),'crowd_raster.slang',entry,slots,stage)
               for entry,slots,stage in [('castCrowd',[0],'vert'),('depthOnly',[],'frag'),
                                         ('resolveCrowd',[0,6],'frag')]}
        src['fill']=tr.build(Path(tmp),'coverage.slang','fill',[],'vert',[tr.EXT],first_zero=True)
    return src


class Bench:
    """One scratch face, one output array. Render all wearers before each resolve."""
    def __init__(self,g,pages,src):
        self.g,self.pages = g,pages
        fn = g.ctx['fn']
        self.gen = fn('glGenQueries',None,I,P)
        self.free = fn('glDeleteQueries',None,I,P)
        self.framebuffer = fn('glBindFramebuffer',None,U,U)
        self.viewport = fn('glViewport',None,I,I,I,I)
        self.select = fn('glBindVertexArray',None,U)
        self.resolve = fn('glDrawArraysInstancedBaseInstance',None,U,I,I,I,U)
        self.scissor = fn('glScissor',None,I,I,I,I)
        self.erase = fn('glClearTexImage',None,U,I,U,U,P)
        self.zero = C.c_float(0.)
        self.cast = g.ctx['program']([(0x8B31,src['castCrowd']),(0x8B30,src['depthOnly'])])
        self.sum = g.ctx['program']([(0x8B31,src['fill']),(0x8B30,src['resolveCrowd'])])
        self.scratch,self.out = U(),U()
        fn('glCreateTextures',None,U,I,P)(0x9100,1,C.byref(self.scratch))
        fn('glTextureStorage2DMultisample',None,U,I,U,I,I,B)(self.scratch,SAMPLES,0x8CAC,SIDE,SIDE,1)
        fn('glCreateTextures',None,U,I,P)(0x8C1A,1,C.byref(self.out))
        fn('glTextureStorage3D',None,U,I,U,I,I,I)(self.out,1,0x8236,SIDE,SIDE,len(pages))
        g._check('allocating D32F and R32UI')
        self.fb,self.vao = (U*2)(),(U*2)()
        fn('glCreateFramebuffers',None,I,P)(2,self.fb)
        fn('glCreateVertexArrays',None,I,P)(2,self.vao)
        g._put(FRAME,np.stack([p.face for p in pages]))
        g._put(INSTANCES,np.arange(len(pages),dtype='u4'))
        for i,(texture,target) in enumerate(((self.scratch,DEPTH),(self.out,COLOUR))):
            fb,vao = self.fb[i],self.vao[i]
            fn('glNamedFramebufferTexture',None,U,U,U,I)(fb,target,texture,0)
            fn('glNamedFramebufferDrawBuffer',None,U,U)(fb,COLOUR if i else 0)
            fn('glNamedFramebufferReadBuffer',None,U,U)(fb,COLOUR if i else 0)
            require(fn('glCheckNamedFramebufferStatus',U,U,U)(fb,FRAMEBUFFER)==0x8CD5,'incomplete target')
            fn('glVertexArrayVertexBuffer',None,U,U,U,S,I)(vao,1,g.buffers[INSTANCES],0,4)
            fn('glVertexArrayBindingDivisor',None,U,U,U)(vao,1,1)
            fn('glVertexArrayAttribBinding',None,U,U,U)(vao,1-i,1)
            fn('glVertexArrayAttribIFormat',None,U,U,I,U,U)(vao,1-i,1,UINT,0)
            g.enable_attribute(vao,1-i)
        vao = self.vao[0]
        fn('glVertexArrayVertexBuffer',None,U,U,U,S,I)(vao,0,g.buffers[VERTICES],0,12)
        fn('glVertexArrayAttribFormat',None,U,U,I,U,B,U)(vao,0,3,0x1406,0,0)
        g.enable_attribute(vao,0)
        fn('glVertexArrayElementBuffer',None,U,U)(vao,g.buffers[INDICES])
        self.framebuffer(FRAMEBUFFER,self.fb[0])
        samples=I()
        fn('glGetIntegerv',None,U,P)(0x80A9,C.byref(samples))
        require(samples.value==SAMPLES,'wrong sample count')
        fn('glBindTextureUnit',None,U,U)(6,self.scratch)
        g.enable(0x809D)  # multisampling, no per-sample fragment shader
        g.disable(0x0B44)
        g.enable(0x0C11)  # scissor
        g._check('crowd bindings')

    def draw(self,work,resolve=True,dense=False,unculled=0):
        g = self.g
        for j in work:
            p = self.pages[j]
            self.framebuffer(FRAMEBUFFER,self.fb[0])
            self.select(self.vao[0])
            g.use(self.cast)
            g.enable(DEPTH_TEST)
            self.viewport(0,0,p.side,p.side)
            self.scissor(0,0,SIDE,SIDE)
            g.clear(0x1801,0,C.byref(self.zero))
            if unculled:
                g.elements(4,UINT,20*j*unculled,unculled,0)
            else:
                g.elements(4,UINT,p.offset,len(p.members),0)
            if resolve:
                self.framebuffer(FRAMEBUFFER,self.fb[1])
                self.select(self.vao[1])
                g.use(self.sum)
                g.disable(DEPTH_TEST)
                if not dense:
                    self.scissor(*p.rect)
                self.resolve(4,0,3,1,j)

    def validate(self,work,cmd,unculled):
        # Clear all unowned output pixels in the diagnostic only. A consumer
        # must independently reject texels outside the published support.
        storage = np.empty((len(work),SIDE,SIDE),'u4')
        def capture(dense,count=0):
            self.erase(self.out,0,0x8D94,UINT,None)
            self.draw(work,dense=dense,unculled=count)
            self.g.texture_read(self.out,0,0x8D94,UINT,storage.nbytes,storage.ctypes.data)
            self.g._check('resolved vote readback')
        capture(False)
        reference = storage.copy()
        capture(True)
        require(np.array_equal(reference,storage),'scissor lost votes or changed depth')
        self.g._put(COMMANDS,unculled)
        capture(True,len(unculled)//len(work))
        require(np.array_equal(reference,storage),'AABB rejected a contributing wearer')
        self.g._put(COMMANDS,cmd)
        a = (storage>>24).astype('u1') & 15
        b = (storage>>28).astype('u1')
        require((a+b<=SAMPLES).all() and (a>0).any() and (b>0).any() and
                not np.any((a==0)&(storage!=0)),'bad eight-vote encoding')
        return (a+b)[:,16:-16,16:-16].copy(),dict(texels_per_check=storage.size,coverage=int((a+b).sum()),
                    two_depth_pixels=int((b>0).sum()),nonempty_faces=int(storage.any(axis=(1,2)).sum()),
                    scissor_mismatches=0,wearer_cull_mismatches=0)

    def counters(self,work,expected):
        targets = dict(submitted=rpt.PRIMITIVES,vertex_invocations=rpt.VERTEX_INVOCATIONS,
                       samples_passed=0x8914)
        ids = (U*len(targets))()
        self.gen(len(ids),ids)
        for target,q in zip(targets.values(),ids):
            self.g.begin(target,q)
        self.draw(work,resolve=False)
        for target in reversed(list(targets.values())):
            self.g.end(target)
        counts = {name:rpt.query_value(self.g,q) for name,q in zip(targets,ids)}
        self.free(len(ids),ids)
        self.g._check('crowd statistics')
        require(counts['submitted']==expected and counts['vertex_invocations']>0,'wrong submission count')
        return counts

    def timing(self,work,warm,samples):
        # Counters and readbacks are outside these queries. Rotate the two
        # orderings, and collect only after all corresponding draws.
        ids = (U*(2*(warm+samples)))()
        self.gen(len(ids),ids)
        jobs=[]
        for i in range(warm+samples):
            for resolve in (i%2,1-i%2):
                q=ids[len(jobs)]
                self.g.begin(ELAPSED,q)
                self.draw(work,resolve=resolve)
                self.g.end(ELAPSED)
                jobs.append((q,'raster_resolve' if resolve else 'raster'))
        groups = defaultdict(list)
        for q,name in jobs[2*warm:]:
            groups[name].append(rpt.query_value(self.g,q))
        self.free(len(ids),ids)
        self.g._check('crowd timers')
        require(all(len(t)==samples and min(t)>0 for t in groups.values()),'invalid timer report')
        return {name:tr.stats(t).tolist() for name,t in groups.items()}


def run(folder,warm,samples):
    poses,heights,origin,census = inputs(folder)
    crowd = place(poses,heights,origin,np.asarray(census.eye))
    pages,layout_stats = layout(crowd,census)
    print(layout_stats,flush=True)
    src=shaders()
    votes={}
    with Renderer(SIDE,SIDE) as g:
        gpu=Bench(g,pages,src)
        results={}
        for name in ('body','proxy','hybrid','full'):
            v,t,cmd,sizes,unculled=pack(poses,crowd,pages,name)
            g._put(VERTICES,v)
            g._put(INDICES,t)
            g._put(COMMANDS,cmd)
            g._check('staging crowd')
            row=results[name]=dict(vertices=len(v),triangles=sum(sizes),
                                   triangles_per_wearer=[min(sizes),max(sizes)])
            del v,t
            all_faces=range(len(pages))
            votes[name],row['validation']=gpu.validate(all_faces,cmd,unculled)
            for family in (*FAMILIES,'all'):
                work=[j for j,p in enumerate(pages) if family=='all' or p.family==family]
                expected=sum(sizes[i] for j in work for i in pages[j].members)
                stats=gpu.counters(work,expected)
                row[family]=stats
                if family=='all' or name=='proxy':
                    stats['gpu_ms_p50_p95']=gpu.timing(work,warm,samples)
            require(sum(row[k]['submitted'] for k in FAMILIES)==row['all']['submitted']
                    ==int(cmd[:,0].sum())//3,'incomplete family coverage')
            print(name,row['all'],flush=True)
    full=votes['full']
    for name,predicted in votes.items():
        # Pixel counts measure projected support, not correspondence of
        # individual subsamples or correct illumination of any receiver.
        a,b = full>=4,predicted>=4
        results[name]['core_vs_full']=dict(
            majority_iou_pct=round(float(100*(a&b).sum()/(a|b).sum()),3),
            votes_pct=round(float(100*predicted.sum()/full.sum()),3),
            full_only_pixels=int((a&~b).sum()),predicted_only_pixels=int((b&~a).sum()))
    return dict(spdx='GPL-3.0-or-later',device=g.info['device'],gl=g.info['gl'],
        source_sha256={p.name:sha(p.read_bytes()) for p in (HEADER,ADAPTER,Path(__file__))},
        glsl_sha256={k:sha(s.encode()) for k,s in src.items()},
        interior=512,guard=16,samples=SAMPLES,wearers=len(crowd),poses=len(poses),
        warmup=warm,measured=samples,layout=layout_stats,variants=results,
        scope=[
            'Ten independent placements per pose on a synthetic 10 by 6 grid. Six poses of one M1 wearer, final recorded lamp census. No measured crowd FPS.',
            'Body uses 3720 triangles. Proxy adds 48 native 24-triangle shell patches in packet order, warm-cache model. Hybrid retains one central full wearer.',
            'Full uses every nonzero-base-alpha triangle, no texture tests. Every mode is opaque, two-sided and already posed. No claim of visual parity.',
            'One conservative common AABB per wearer across variants. Whole-wearer draws for intersecting face frusta. No per-block, beam, or receiver culling.',
            'One 544-square reversed D32F scratch face with 8 samples, full clear and one MDI per face. Same 16-pixel guard for every projection.',
            'Independent R32UI resolve packs two axial means and counts. Check dense resolve and all 60 draws on each selected face. Outside support is invalid.',
            'Core IoU uses at least four of eight votes on the 512 interior. This compares projected silhouettes only and excludes receiver tests and depth errors.',
            'Elapsed queries include GL command gaps and exclude upload, skinning, CPU selection, scene geometry, receiver reads, and presentation. Pipeline counters are raster-only.',
            'Comparison estimates work in this fixture. It does not time the live viewer shaders or predict a speedup over the detailed viewer path.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--output',type=Path)
    parser.add_argument('--warmup',type=int,default=4)
    parser.add_argument('--runs',type=int,default=20)
    args=parser.parse_args()
    require(args.runs>0 and args.warmup>=0,'invalid sample counts')
    result=run(args.folder,args.warmup,args.runs)
    if args.output:
        args.output.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8')
