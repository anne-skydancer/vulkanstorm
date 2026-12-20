# SPDX-License-Identifier: GPL-3.0-or-later
"""Chapter 70. Compare per-tile and global history guards for neighbouring hair locks."""
import argparse
import ctypes as C
import hashlib
import json
from pathlib import Path
import tempfile
from unittest.mock import patch

import numpy as np

import pose_reconstruct as prev
from pose_reconstruct import (require, replace, build, glass, painting, pose, VS, FS, U, I, P, S,
                              HERE, SHADERS, STRIDE)

TILE=8
MODES=('camera','closed','global','local')
BYTE=0x1401
R8UI=0x8232


def local_resolve(source):
    source=prev.temporal(source)
    source=replace(source,'    uint bits = texelFetch(currentBits, px, 0).r;', '''
    float tag = texelFetch(alpha_st_mask, px, 0).r;
    if (tag > .82 && tag < .95)
    {
        write_out(cur,total,1.0);
        return;
    }
    if (tag > .70 && tag < .80)
    {
        // Only a proved unchanged contributor set and opaque surface
        // reach this path. Never sample history across the tile boundary.
        puv = (vec2(px) + .5) / vec2(size);
    }
    else
    {
    uint bits = texelFetch(currentBits, px, 0).r;''')
    return replace(source,'    float last_total = st_last_total(puv, size);',
                          '    }\n    float last_total = st_last_total(puv, size);')


def bounds(layer,kind,t,w,h):
    # This fixture has two affine motions. The moving palette gives
    # x' = x + t * (2*y/h - 1) for every vertex, including offscreen
    # endpoints. Interpolation preserves that relation on every triangle.
    # Within the viewport the horizontal displacement is at most abs(t).
    geo=layer[-1]
    if geo.get('unknown') or geo['kind']!=1 or kind not in ('still','rigged','rigid'):
        return 0,w
    a=geo['angle']
    strips=np.asarray(geo['strips']).reshape(-1,4)
    if not np.isfinite(strips).all() or not abs(a)<.36:
        return 0,w
    radius=abs(np.tan(a))*h*.5+strips[:,1]/np.cos(a)+1.
    if kind=='rigged':
        radius+=abs(t)
    x=strips[:,0]+(t if kind=='rigid' else 0)
    return max(0,int(np.floor(min(x-radius)))),min(w,int(np.ceil(max(x+radius))))


def pair(g):
    # Ten foreground sheets per lock. Offset depths to maintain a unique
    # depth order even when the two locks overlap. Both sets are in one draw list.
    w=g['W']
    layers=[]
    for side in (-1,1):
        for z,a,rgb,seed,glow,original in g['pan_scene']('S10'):
            strips=np.array(original['strips']).reshape(-1,4)
            if w==128:
                strips=strips[(strips[:,0]-w/2)*side>=8]
            else:
                strips[:,0]+=w*(.5+.25*side)-np.mean(strips[:,0])
            require(0<len(strips)<=160,'strips')
            geo=dict(original,strips=strips.ravel().tolist(),side=side)
            layers.append((z+.015*(side>0),a,rgb,seed+20*(side>0),glow,geo))
    return layers


class Trial(prev.Trial):
    def __init__(self,width=128,height=32):
        super().__init__(width,height)
        g=self.g
        fn=g['fn']
        fn('glDeleteBuffers',None,I,P)(1,C.byref(self.ubo))
        fn('glCreateBuffers',None,I,P)(1,C.byref(self.ubo))
        fn('glNamedBufferStorage',None,U,S,P,U)(self.ubo,STRIDE*32,None,0x100)
        with tempfile.TemporaryDirectory(prefix='m5-local70-',dir=HERE.parents[2]/'.fixture-tmp/m01') as tmp:
            src=build(Path(tmp),SHADERS/'local_hair.slang','localMeasurement',
                      [0,1,2,3,4,6,7,8],'frag')
        self.local=g['program']([(VS,g['screen_vertex']),(FS,src)])
        g['use'](self.local)
        for key,unit in [('accumulation',4),('transmission',5),('stochasticDepth',6),
                         ('opaqueDepth',11),('coverage',13),('ranges',12),
                         ('oldOpaque',15),('dirtyTiles',16)]:
            loc=g['loc'](self.local,(key+'_0').encode())
            require(loc>=0,key)
            g['uniform1i'](loc,unit)
        self.guard=g['program']([(VS,g['screen_vertex']),
                                 (FS,local_resolve(g['viewer']('alphaStochasticResolveF.glsl'))),
                                 (FS,g['viewer']('stochasticResolveUtilF.glsl'))])
        self.depth=g['tex2d'](g['D24'],g['DEPTH_COMP'],g['FLOAT'])
        self.tiles=np.empty(((height+7)//8,(width+7)//8),'u1')
        require(self.tiles.shape[1]%4==0,'unpack alignment')
        self.dirty=g['tex2d'](R8UI,g['RED_INT'],BYTE,None,*self.tiles.shape[::-1])
        self.copy=fn('glCopyImageSubData',None,U,U,I,I,I,I,U,U,I,I,I,I,I,I,I)
        self.update=fn('glTextureSubImage2D',None,U,I,I,I,I,I,U,U,P)
        require(not g['geterror'](),'local programs')

    def reset(self):
        super().reset()
        self.regions={}
        self.last_depth=None

    def publish(self,layers,kinds,frame,t,last,depth=(),invalidate=False):
        g=self.g
        require(len(kinds)==len(layers)<=32,'schedule')
        g['TEMPORAL_FRAME'][0]=frame
        g['set_opaque'](1.,occluder=depth)
        prior=self.previous
        previous_bounds=self.regions
        with patch.object(prev,'pose',lambda kind,time,i:pose(kind[i],time,i)):
            self.packets(layers,kinds,t,last)
        self.regions={i:bounds(layer,kinds[i],t,self.w,self.h) for i,layer in enumerate(layers)}
        self.stable_depth=self.last_depth==depth and not invalidate
        self.last_depth=depth
        unknown=any(layer[-1].get('unknown') for layer in layers)
        self.tiles.fill(int(invalidate or not prior or unknown))
        # Diff the actual published state. An exit needs the previous bound
        # even if no primitive from that object reaches opacity this frame.
        for i in prior.keys() | self.previous.keys():
            if prior.get(i)!=self.previous.get(i):
                for regions in (previous_bounds,self.regions):
                    if i in regions:
                        lo,hi=regions[i]
                        if lo<hi:
                            self.tiles[:,lo//TILE:(hi+TILE-1)//TILE]=1

    def render(self,layers,mode,readback=True):
        if mode!='local':
            old={'camera':'camera','closed':'candidate','global':'settled'}[mode]
            return self.draw(layers,old,readback=readback,stable_opaque=self.stable_depth)
        g=self.g
        # Use the same metadata as Chapter 68. Only the measurement and
        # history policy change. The fourth ping-pong history is independent.
        self.update(self.dirty,0,0,0,*self.tiles.shape[::-1],g['RED_INT'],BYTE,self.tiles.ctypes.data)
        self.bind(15,self.depth)
        self.bind(16,self.dirty)
        old=self.measure['candidate'],self.guarded,self.histories['candidate']
        self.measure['candidate'],self.guarded,self.histories['candidate']=(
            self.local,self.guard,self.histories['pose'])
        try:
            result=self.draw(layers,'candidate',readback=readback)
        finally:
            self.measure['candidate'],self.guarded,self.histories['candidate']=old
        self.copy(g['opaque_depth'],g['TEX2D'],0,0,0,0,self.depth,g['TEX2D'],0,0,0,0,self.w,self.h,1)
        require(not g['geterror'](),'save previous depth')
        return result

    def run(self,layers,frame,t,last,depth=(),kinds=None,invalidate=False):
        if kinds is None:
            kinds=['still' if layer[-1]['side']<0 else 'rigged' for layer in layers]
        self.publish(layers,kinds,frame,t,last,depth,invalidate)
        ref=self.g['sorted_reference'](layers,painting.BG)
        out={k:self.render(layers,k) for k in MODES}
        if depth:
            # Tests only place an opaque rectangle in front of every strip.
            require(depth[1]<.5,'foreground depth')
            ref[:,depth[0]:]=painting.BG
        return ref[:,:,:3],out

    def local_state(self):
        h=self.histories['pose']
        now=self.texture(h['cur'],self.g['RGBA'],4)
        after=self.texture(h['tex'][h['idx']],self.g['RGBA'],4)
        tag=self.texture(h['mask'])[...,0]
        return tag,np.all(now==after,axis=-1)


def metrics(series,roi):
    result={}
    for phase,r in [('still',series[16:24]),('move',series[24:40]),('stop',series[-8:])]:
        ref=np.stack([a[roi] for a,b in r]).astype('f8')
        out=result[phase]={}
        for mode in MODES:
            images=np.stack([b[mode][0][roi] for a,b in r]).astype('f8')
            out[mode]=glass.metrics(images,ref)
            out[mode]['mean_left_out']=float(np.mean([b[mode][1][roi] for a,b in r],dtype='f8'))
    return result


def compare(trial):
    trial.reset()
    layers=pair(trial.g)
    rows=[]
    dirty=[]
    for frame in range(1,57):
        t=min(16,max(0,frame-24))
        last=min(16,max(0,frame-25))
        rows.append(trial.run(layers,frame,t,last))
        dirty.append(float(trial.tiles.mean()))
    result={'dirty_share':dirty}
    for name,roi in [('left',np.s_[3:-3,8:36]),('right',np.s_[3:-3,92:120]),
                     ('boundary',np.s_[3:-3,44:84]),('whole',np.s_[:,:])]:
        report=result[name]=metrics(rows,roi)
        for phase in ('move','stop'):
            print(name,phase,*(round(report[phase][k]['step_rms'],5) for k in MODES),flush=True)
    m=result['left']['move']
    require(m['local']['step_rms']<.2*m['global']['step_rms'],'static grain')
    require(m['local']['step_rms']<=1.01*m['camera']['step_rms'],'static regression')
    require(result['right']['stop']['local']['step_rms']<.2*result['right']['stop']['closed']['step_rms'],
            'no recovery after stop')
    for metric in ('rmse','step_rms'):
        full=result['whole']['move']
        require(full['local'][metric]<full['global'][metric],'local '+metric)
    return result


def controls(trial):
    g=trial.g
    _,xx=np.indices((trial.h,trial.w))
    result={}
    for event in ('still','arrival','exit','exit_current_only','edit','replace','move','uncover',
                  'depth_only','unbounded','unknown'):
        trial.reset()
        layers=g['pan_scene']('T3')
        # A fourth sheet fills the whole viewport. Three-slot history is
        # unavailable everywhere. A nearly transparent fifth sheet tests
        # whether a change smaller than the opacity gate is still caught.
        z,a,rgb,seed,glow,geo=layers[-1]
        layers.append((z+.05,.001,rgb,17,glow,dict(geo)))
        patch_layer=g['L'](.38,.001,(1.,.8,.2),seed=22,
            slope=dict(kind=1,strips=[72.,4.,0.,0.],angle=0.,period=5.,tdir=(1.,0.),phase=0.))
        if event!='arrival':
            layers.append(patch_layer)
        old_depth={'uncover':(65,.3),'depth_only':(65,.92)}.get(event,())
        depth=(82,.3) if event=='uncover' else ()
        trial.publish(layers,['still']*len(layers),7,0,0,old_depth)
        for mode in MODES:
            trial.render(layers,mode)
        if event=='arrival':
            layers.append(patch_layer)
        elif event in ('exit','exit_current_only'):
            layers.pop()
        elif event in ('edit','unbounded'):
            patch_layer[-1]['phase']+=1
            patch_layer[-1]['unknown']=event=='unbounded'
        elif event=='replace':
            z,a,rgb,seed,glow,geo=layers[-1]
            layers[-1]=(z,a,rgb,seed+1,glow,geo)
        kinds=['still']*len(layers)
        if event=='move':
            kinds[-1]='rigid'
        trial.publish(layers,kinds,8,24,0,depth,invalidate=event=='unknown')
        if event=='exit_current_only':
            # Negative control. No arriving primitive marks the vacated tiles.
            trial.tiles.fill(0)
        out={mode:trial.render(layers,mode) for mode in MODES}
        tag,equal=trial.local_state()
        left=out['local'][1]
        veto=(xx>=64)&(xx<80)
        if event in ('still','exit_current_only'):
            veto=xx<0
        elif event=='move':
            veto|=(xx>=88)&(xx<104)
        elif event in ('uncover','depth_only'):
            veto=xx>=65
            visible=veto&(xx<82) if event=='uncover' else veto
            require(np.all((tag>.82)[visible] & (tag<.95)[visible]),('missing depth tag',event))
        elif event in ('unknown','unbounded'):
            veto=xx>=0
        require(np.all((left==1)[veto] & equal[veto]),('history leak',event))
        require(np.all(left[~veto]==0) and np.all(((tag>.70)&(tag<.80))[~veto]),
                ('lost history',event))
        vacated=(xx>=68)&(xx<76)
        record=result[event]=dict(dirty=int(trial.tiles.sum()),current=int(equal.sum()),
            retained_at_patch=int(np.sum(vacated&(left==0))),
            discarded={mode:int(np.sum(out[mode][1]==1)) for mode in MODES})
        print(event,record['dirty'],*record['discarded'].values(),flush=True)
    require(result['exit_current_only']['retained_at_patch']==256 and
            result['exit']['retained_at_patch']==0,'exit negative control')
    return result


def timing(trial):
    g=trial.g
    fn=g['fn']
    gen=fn('glGenQueries',None,I,P)
    begin=fn('glBeginQuery',None,U,U)
    end=fn('glEndQuery',None,U)
    result=fn('glGetQueryObjectui64v',None,U,U,P)
    delete=fn('glDeleteQueries',None,I,P)
    trial.reset()
    layers=pair(g)
    kinds=['still' if layer[-1]['side']<0 else 'rigged' for layer in layers]
    sequence=('camera','global','local')
    pending=[]
    shares=[]
    warm,measured=12,36
    for frame in range(warm+measured):
        trial.publish(layers,kinds,frame+1,frame,max(0,frame-1))
        shift=frame%len(sequence)
        if frame>=warm:
            shares.append(float(trial.tiles.mean()))
        for mode in sequence[shift:]+sequence[:shift]:
            query=U()
            gen(1,C.byref(query))
            begin(0x88bf,query)
            trial.render(layers,mode,readback=False)
            end(0x88bf)
            pending.append((frame,mode,query))
    samples={k:[] for k in sequence}
    for frame,mode,query in pending:
        ns=C.c_uint64()
        result(query,0x8866,C.byref(ns))
        delete(1,C.byref(query))
        if frame>=warm:
            require(ns.value>0,'timer query')
            samples[mode].append(ns.value/1e6)
    require(not g['geterror'](),'timing')
    timings={k:dict(median_ms=float(np.median(v)),p95_ms=float(np.percentile(v,95)),ms=v)
             for k,v in samples.items()}
    print('1080p',*(round(timings[k]['median_ms'],4) for k in sequence),flush=True)
    return dict(dirty_share=shares,timing=timings)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--time',action='store_true')
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    trial=Trial(1920,1080) if args.time else Trial()
    report=prev.provenance(trial.g)
    for file in (Path(__file__),SHADERS/'local_hair.slang'):
        report['sources'][file.name]=hashlib.sha256(file.read_bytes()).hexdigest()
    if args.time:
        report.update(scope='Synthetic 1920 x 1080 x 8. Two locks, ten sheets of 160 strips each. '
                            'Full alpha GPU elapsed including local tile upload and D24 copy. '
                            'CPU bounds, palettes, upload of geometry and sorted reference excluded. '
                            '12 warm-up frames, 36 timed, rotating order. No viewer.',
                      **timing(trial))
        name='local-hair-time.json'
    else:
        report.update(scope='Synthetic 128 x 32 x 8. Sorted linear RGB. Last 8 of 24 stationary, all 16 '
                            'moving, last 8 of 16 stopped frames. Two ten-layer locks. Camera history, '
                            'three-slot guard, global fallback, local fallback. No viewer.',
                      controls=controls(trial),results=compare(trial))
        name='local-hair.json'
    if args.record:
        (HERE.parent/'evidence'/name).write_bytes((json.dumps(report,indent=2,allow_nan=False)+'\n').encode())
