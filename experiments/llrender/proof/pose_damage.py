# SPDX-License-Identifier: GPL-3.0-or-later
"""Incremental point and wide lamp depth on six complete, frozen-view M1GM poses."""
import argparse
from collections import Counter
import ctypes as C
from dataclasses import dataclass
import json
import os
from pathlib import Path
import tempfile

import reuse_replay as rr  # sets BLAS thread count before importing NumPy
import numpy as np
from replay import require, sha
from room_gpu import Renderer, VERTICES, INDICES, COMMANDS, U, I, P, FLOAT, UINT, FRAMEBUFFER

rpt, tr = rr.rpt, rr.tr
TARGET = rr.TARGET.with_name('pose-damage.json')
SIDE, PAGE = rpt.SIDE, 32
N = SIDE//PAGE


def footprints(v,tri,edges,faces):
    """Conservative half-open page rectangles from the current input alone."""
    points = v[tri.ravel()]
    lo = np.minimum.reduceat(points,edges[:-1],axis=0).astype(float)
    hi = np.maximum.reduceat(points,edges[:-1],axis=0).astype(float)
    mid,half = (lo+hi)*.5,(hi-lo)*.5
    rectangles = []
    crossings = 0
    for face in faces.astype(float):
        origin,near,far = face[0,:3],face[0,3],face[3,3]
        axes = face[1:,:3].T
        centre = (mid-origin) @ axes
        # Absolute products before subtraction. Inflate each interval and
        # leave one additional texel around the projected rectangle.
        scale = (abs(mid)+half+abs(origin)) @ abs(axes)
        delta = half @ abs(axes)+64*np.finfo('f4').eps*(1+scale+far)
        a,b = centre-delta,centre+delta
        intersects = ((b[:,2]>=near) & (a[:,2]<=far) &
                      (a[:,:2]<=b[:,2:]).all(1) & (b[:,:2]>=-b[:,2:]).all(1))
        crossing = intersects & (a[:,2]<=near)
        crossings += int(crossing.sum())
        active = intersects & ~crossing
        low,high = a[active,:2],b[active,:2]
        front,back = a[active,2:],b[active,2:]
        start = (np.minimum(low/front,low/back)+1)*(SIDE/2)-1
        stop = (np.maximum(high/front,high/back)+1)*(SIDE/2)+1
        r = np.zeros((len(mid),4),'i4')
        r[crossing,2:] = N
        r[active,:2] = np.floor(np.clip(start/PAGE,0,N))
        r[active,2:] = np.ceil(np.clip(stop/PAGE,0,N))
        require((r[intersects,2:]>r[intersects,:2]).all(),'empty projected range')
        rectangles.append(r)
    return np.array(rectangles),crossings


@dataclass
class Pose:
    edges: np.ndarray
    labels: list
    states: list
    rect: np.ndarray
    baseline: np.ndarray
    crossings: int


def describe(tick,parts,v,tri,faces,commands,block):
    """Validate identities and topology. Compare exact indexed input bytes, never depth."""
    ids = [(kind,p.key,p.face) for p,_,kind in parts]
    counts = Counter(ids)
    labels,states,edges = [],[],[0]
    for ordinal,((part,base,_),identity) in enumerate(zip(parts,ids)):
        # Ambiguous parts cannot inherit data from another capture.
        if counts[identity] != 1:
            identity += (tick,ordinal)
        local = part.indices
        require(np.array_equal(tri.ravel()[edges[-1]:edges[-1]+len(local)],local+base),
                'part order drift')
        topology = (len(part.vertices),local.tobytes())
        for begin in range(0,len(local),block):
            indices = local[begin:begin+block]
            labels.append((identity,topology,begin))
            states.append(v[indices+base].tobytes())
            edges.append(edges[-1]+len(indices))
    require(edges[-1]==tri.size and len(set(labels))==len(labels),'unresolved part or block')
    edges = np.asarray(edges)
    baseline = np.zeros((len(faces),len(labels)),bool)
    for count,instances,first,offset,layer in commands:
        start,end = np.searchsorted(edges,[first,first+count])
        require(instances==1 and offset==0 and edges[start]==first and edges[end]==first+count and
                not baseline[layer,start:end].any(),'misaligned native range')
        baseline[layer,start:end] = True
    rect,crossings = footprints(v,tri,edges,faces)
    return Pose(edges,labels,states,rect,baseline,crossings)


def changes(old,new):
    a,b = dict(zip(old.labels,old.states)),dict(zip(new.labels,new.states))
    same = {k for k in a.keys() & b.keys() if a[k]==b[k]}
    before = np.array([k not in same for k in old.labels])
    after = np.array([k not in same for k in new.labels])
    common = a.keys() & b.keys()
    unchanged_parts = {k[:2] for k in common}-{k[:2] for k in (a.keys() | b.keys())-same}
    stats = Counter(added=len(b.keys()-a.keys()),removed=len(a.keys()-b.keys()),
                    changed=len(common)-len(same),unchanged=len(same),
                    unchanged_parts=len(unchanged_parts),
                    unchanged_triangles=int(np.diff(new.edges)[~after].sum())//3)
    require(stats['changed']+stats['removed']==before.sum() and
            stats['changed']+stats['added']==after.sum(),'block balance')
    return before,after,stats


def fill(mask,rect):
    for layer,r in enumerate(rect):
        for x,y,u,w in r[r[:,2]>0]:
            mask[layer,y:w,x:u] = True


def regions(mask):
    """Merge matching horizontal runs vertically. No overlap or clean pixels."""
    for layer,tiles in enumerate(mask):
        live = {}
        for y,row in enumerate(np.vstack((tiles,np.zeros(N,bool)))):
            edges = np.flatnonzero(np.diff(np.r_[False,row,False]))
            spans = set(zip(edges[::2],edges[1::2]))
            for x,u in list(live):
                if (x,u) not in spans:
                    yield layer,x,live.pop((x,u)),u,y
            for span in sorted(spans):
                live.setdefault(span,y)


def plan(old,new):
    damaged = np.zeros((len(new.rect),N,N),bool)
    stats = Counter(blocks=len(new.labels),parts=len({k[0] for k in new.labels}),
                    triangles=int(new.edges[-1])//3,near_crossings=new.crossings,
                    pages=damaged.size,texels=damaged.size*PAGE**2)
    if old is None:
        damaged[:] = True
        changed = np.ones(len(new.labels),bool)
    else:
        departed,changed,delta = changes(old,new)
        stats.update(delta)
        fill(damaged,old.rect[:,departed])
        stats['old_pages'] = int(damaged.sum())
        fill(damaged,new.rect[:,changed])
    stats['dirty_pages'] = int(damaged.sum())
    stats['dirty_faces'] = int(damaged.any(axis=(1,2)).sum())
    visible = new.baseline & (new.rect[:,:,2]>0)
    submitted = np.zeros_like(visible)
    rendered = np.zeros_like(damaged)
    jobs = []
    commands = []
    lengths = np.diff(new.edges)//3
    for layer,left,bottom,right,top in regions(damaged):
        require(not rendered[layer,bottom:top,left:right].any(),'duplicate restore')
        rendered[layer,bottom:top,left:right] = True
        x,y,u,w = new.rect[layer].T
        select = visible[layer] & (x<right) & (y<top) & (u>left) & (w>bottom)
        submitted[layer] |= select
        first = len(commands)
        # Redraw all intersecting CURRENT blocks, including the unchanged
        # caster exposed when a nearer moving blocker vacates a texel.
        runs = np.flatnonzero(np.diff(np.r_[False,select,False]))
        for a,b in zip(new.edges[runs[::2]],new.edges[runs[1::2]]):
            commands.append((b-a,1,a,0,layer))
        jobs.append((layer,left*PAGE,bottom*PAGE,(right-left)*PAGE,
                     (top-bottom)*PAGE,first,len(commands)-first))
    require(np.array_equal(rendered,damaged),'damage partition')
    require(np.all(submitted[:,changed]==visible[:,changed]),'missed changed geometry')
    # Distinguish savings from tighter spatial rejection, temporal reuse,
    # and duplication across separate scissored rectangles.
    for name,mask in [('native',new.baseline),('spatial',visible),('unique',submitted)]:
        stats[name] = int((mask @ lengths).sum())
    stats.update(dense=stats['triangles']*len(new.rect),rectangles=len(jobs),
                 restored_texels=stats['dirty_pages']*PAGE**2,
                 submitted=int(sum(c[0] for c in commands))//3,
                 unchanged_replayed=int((submitted[:,~changed] @ lengths[~changed]).sum()))
    stats['temporal_saved'] = stats['spatial']-stats['unique']
    stats['extra_submissions'] = stats['submitted']-stats['unique']
    require(stats['native']>=stats['spatial']>=stats['unique'] and
            stats['extra_submissions']>=0,'work accounting')
    return jobs,np.asarray(commands,'u4').reshape(-1,5),damaged,stats


class Fixture:
    """Persistent D32F plus independent dense, selected and fixed controls."""
    def __init__(self,g,shaders,faces):
        self.ref = tr.Replay(g,shaders,faces,side=SIDE)
        self.live = tr.Replay(g,shaders,faces,side=SIDE)
        self.g = g
        fn = g.ctx['fn']
        self.bind = fn('glBindFramebuffer',None,U,U)
        self.clip = fn('glScissor',None,I,I,I,I)
        self.copy = fn('glCopyImageSubData',None,U,U,I,I,I,I,U,U,I,I,I,I,I,I,I)
        self.static = U()
        fn('glCreateTextures',None,U,I,P)(0x8C1A,1,C.byref(self.static))
        fn('glTextureStorage3D',None,U,I,U,I,I,I)(self.static,1,0x8CAC,SIDE,SIDE,len(faces))
        # Nonzero fixed backdrop plus a nearer opaque strip at each
        # guard edge. Restoring to empty is detectably wrong.
        for x,width,value in [(0,SIDE,1.e-6),(0,16,.9),(SIDE-16,16,.9)]:
            self.ref.clear(self.static,0,x,0,0,width,SIDE,len(faces),0x1902,FLOAT,
                           C.byref(C.c_float(value)))
        self.fixed = self.read(self.static)
        self.prior = None

    def read(self,tex):
        depth = np.empty((self.ref.n,SIDE,SIDE),'f4')
        self.g.texture_read(tex,0,0x1902,FLOAT,depth.nbytes,depth.ctypes.data)
        self.g._check('depth validation')
        return depth.view('u4')

    def restore(self,tex,layer,x,y,width,height,count=1):
        self.copy(self.static,0x8C1A,0,x,y,layer,tex,0x8C1A,0,x,y,layer,width,height,count)

    def verify(self,v,tri,native,plan_data,*,first=None):
        jobs,commands,damaged,stats = plan_data
        g = self.g
        dense = np.array([(tri.size,1,0,0,i) for i in range(self.ref.n)],'u4')
        g._put(VERTICES,v)
        g._put(INDICES,tri)
        g._put(COMMANDS,np.concatenate((dense,native,commands)))
        self.bind(FRAMEBUFFER,self.ref.fb)
        g.use(self.ref.cast)
        # Compare baseline and unculled depth without the fixed backdrop
        # first. This also pins the first point views to the prior proof.
        raw = rpt.read(self.ref,[(0,len(dense))])
        if first:
            require(sha(raw[:first['faces']])==first['depth_sha256'],'initial point depth changed')
        require(np.array_equal(raw,rpt.read(self.ref,[(dense.nbytes,len(native))])),
                'native culler differs from full draw')
        self.restore(self.ref.tex,0,0,0,SIDE,SIDE,self.ref.n)
        g.elements(4,UINT,0,len(dense),0)
        expected = self.read(self.ref.tex)
        require(np.array_equal(expected,np.maximum(raw,self.fixed)),'static composition')
        self.bind(FRAMEBUFFER,self.live.fb)
        g.use(self.live.cast)
        query = U()
        self.live.queries(1,C.byref(query))
        g.begin(rpt.PRIMITIVES,query)
        g.enable(0x0C11)  # SCISSOR_TEST
        for layer,x,y,width,height,offset,count in jobs:
            self.restore(self.live.tex,layer,x,y,width,height)
            if count:
                self.clip(x,y,width,height)
                g.elements(4,UINT,dense.nbytes+native.nbytes+20*offset,count,0)
        g.disable(0x0C11)
        g.end(rpt.PRIMITIVES)
        result = self.read(self.live.tex)
        require(rpt.query_value(g,query)==stats['submitted'],'submitted triangle count')
        require(np.array_equal(result,expected),'incremental D32F mismatch')
        stats['mismatches'] = int((result!=expected).sum())
        stats['visible_depth'] = int((result!=self.fixed).sum())
        if self.prior is not None:
            # Validation only. No planner receives a raster result.
            delta = self.prior!=expected
            touched = delta.reshape(self.ref.n,N,PAGE,N,PAGE).any(axis=(2,4))
            require(not (touched & ~damaged).any(),'modified clean page')
            stats.update(changed_depth_texels=int(delta.sum()),changed_depth_pages=int(touched.sum()),
                         vacated_to_fixed=int((delta & (expected==self.fixed)).sum()),
                         exposed_deeper=int(((self.prior>expected)&(expected>self.fixed)).sum()))
        self.prior = expected
        return sha(expected)


def control(g,shaders):
    """Fixed rear triangle behind a shorter-lived near triangle and a bare area."""
    face = np.array([[[0,0,0,.05],[512/544,0,0,0],[0,512/544,0,0],[0,0,-1,4]]],'f4')
    test = Fixture(g,shaders,face)
    last = None
    samples = []
    for frame,front in enumerate([True,False,False,True]):
        v = np.array([[-.45,-.4,-1],[.18,-.4,-1],[-.1,.35,-1],
                      [-.12,-.12,-.5],[.23,-.12,-.5],[.03,.13,-.5]],'f4')[:6 if front else 3]
        tri = np.arange(len(v),dtype='u4').reshape(-1,3)
        edges = np.arange(0,tri.size+1,3)
        labels = [((k,),(),0) for k in range(len(tri))]
        rect,crossings = footprints(v,tri,edges,face)
        pose = Pose(edges,labels,[v[t].tobytes() for t in tri],rect,
                    np.ones((1,len(tri)),bool),crossings)
        work = plan(last,pose)
        test.verify(v,tri,np.array([(tri.size,1,0,0,0)],'u4'),work)
        samples.append(work[-1])
        last = pose
    deletion,unchanged,added = samples[1:]
    require(deletion['removed']==deletion['unchanged_replayed']==1 and
            deletion['vacated_to_fixed'] and deletion['exposed_deeper'] and
            unchanged['dirty_pages']==unchanged['submitted']==0 and
            added['added']==added['unchanged_replayed']==1,'vacated overlap control')
    v = np.array([[0,0,-.01],[.01,0,-1],[0,.01,-1]],'f4')
    rect,n = footprints(v,np.array([[0,1,2]]),np.array([0,3]),face)
    require(n==1 and rect.tolist()==[[[0,0,N,N]]],'near crossing')
    return dict(vacated_to_fixed=deletion['vacated_to_fixed'],exposed_deeper=deletion['exposed_deeper'],
                unchanged_redraws=deletion['unchanged_replayed'],idle_draws=unchanged['submitted'],
                addition_draws=added['submitted'],near_crossing_pages=N*N,
                texels=sum(s['texels'] for s in samples),mismatches=0)


def run(folder,lib):
    reference = json.loads(rr.TARGET.read_bytes())
    shaders = tr.shaders()
    require(all(reference[k]==v for k,v in rr.sources().items()) and
            {k:sha(s.encode()) for k,s in shaders.items()}==reference['glsl_sha256'],
            'range or raster proof changed')
    block = lib.blockSize()
    require(block==reference['block_indices'] and SIDE==544 and SIDE==PAGE*N,'changed dimensions')
    rows,summary,prior = [],Counter(),None
    with Renderer(SIDE,SIDE) as g:
        synthetic = control(g,shaders)
        for (tick,key,bounds,_),pin in zip(tr.st.assignments(folder),reference['poses'],strict=True):
            scene = rpt.vr.sample(folder/'packets'/f'{tick}.m1')
            if prior is None:
                origin,owner = scene.origin,key
                centre,points,lamps = rpt.point_faces(scene,bounds)
                other,spot,groups = rr.projector_faces(scene,bounds)
                wide = groups['wide']['faces']
                require(np.array_equal(centre,other) and len(points)==pin['faces'] and wide,
                        'bad initial views')
                faces = np.vstack((points,spot[:wide]))
                views = rr.matrices(centre,faces)
                gpu = Fixture(g,shaders,faces)
            require(tick==pin['tick'] and scene.origin==origin and owner==key,'world or avatar changed')
            parts = []
            def visit(part,offset,kind):
                if part.material.base[3]!=0:
                    parts.append((part,offset,kind))
            xyz,indices,nz,coverage,digest = tr.st.geometry(folder,tick,key,bounds,on_part=visit)
            require(digest==pin['geometry_sha256'] and coverage['complete_linked_geometry'] and
                    int(nz.sum())==pin['triangles'],'incomplete geometry')
            v = np.ascontiguousarray(xyz-centre,'f4')
            tri = np.ascontiguousarray(indices[nz],'u4')
            native,_,_ = rr.native(lib,parts,xyz,tri,views)
            pose = describe(tick,parts,v,tri,faces,native,block)
            work = plan(prior,pose)
            signature = gpu.verify(v,tri,native,work,first=pin if prior is None else None)
            stats = work[-1]
            if prior is not None:
                summary.update(stats)
            rows.append(dict(tick=tick,geometry_sha256=digest,depth_sha256=signature,**stats))
            print('tick',tick,'pages',stats['dirty_pages'],'native',stats['native'],
                  'submitted',stats['submitted'],'temporal',stats['temporal_saved'],flush=True)
            prior = pose
        require(len(rows)==6 and summary['changed_depth_texels']>0,'missing transitions')
        summary['dirty_percent'] = round(100*summary['dirty_pages']/summary['pages'],4)
        summary['temporal_saved_percent_of_spatial'] = round(100*summary['temporal_saved']/summary['spatial'],4)
        summary['net_saved_percent_of_native'] = round(100*(1-summary['submitted']/summary['native']),4)
        return dict(spdx='GPL-3.0-or-later',device=g.info['device'],gl=g.info['gl'],
                    provenance=dict(source_sha256=sha(Path(__file__).read_bytes()),native=rr.sources(),
                                    glsl=reference['glsl_sha256'],frozen_views_sha256=sha(faces)),
                    side=SIDE,interior=rpt.vr.CORE,guard=rpt.vr.GUARD,page=PAGE,block_indices=block,
                    point_faces=len(points),point_lamps=lamps,wide_faces=wide,wide_lamps=groups['wide']['lamps'],
                    controls=synthetic,all_texels_checked=sum(r['texels'] for r in rows),
                    five_transitions=dict(summary),poses=rows,scope=[
                        'Freeze all guarded point and wide projector faces admitted at the first pose. Same avatar, world origin, projection, guards and rebase for all six sparse samples. Narrow projectors have no guard and are excluded.',
                        'All nonzero base alpha triangles of one full avatar opaque in both windings. CPU skin then float32 rebase. No material animation, texture discard, transmission, other avatars or frame-time claim.',
                        'Identity is packet object slot and generation, part class, face, full topology and block offset. Ambiguity is unique per tick. Unchanged requires identical indexed position bytes. Topology changes retire old blocks and introduce new ones.',
                        'The planner unions old and new projected block boxes for changed, retired and introduced blocks. Near-plane straddles invalidate an entire face. Only inputs determine the plan. Depth comparisons are validation only.',
                        'Persistent GPU D32F. Copy fixed synthetic depth into dirty rectangles then draw all intersecting current blocks under scissor. Validate every bit against full current GPU redraw including guard bands. Compare native versus dense separately without the fixed backdrop.',
                        'Five transitions exclude cold fill. Native uses the compiled current range selector. Spatial tightens it with the projected current boxes. Unique counts overlapping blocks once per face. Temporal_saved is spatial minus unique. Submitted includes rectangle repetition and is checked with GPU primitive queries.'
                    ])


if __name__=='__main__':
    import _ctypes
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    root = tr.REPO/'.fixture-tmp/m01'
    root.mkdir(exist_ok=True,parents=True)
    os.environ['TEMP'] = os.environ['TMP'] = str(root)
    with tempfile.TemporaryDirectory(dir=root) as work:
        lib = rr.build(Path(work))
        try:
            result = run(args.folder,lib)
        finally:
            _ctypes.FreeLibrary(lib._handle)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    require(result==json.loads(TARGET.read_bytes()),'replay drift')
    print(result['five_transitions'])
