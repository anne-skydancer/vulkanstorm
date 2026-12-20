# SPDX-License-Identifier: GPL-3.0-or-later
"""Chapter 68. Live eight-sample opacity, pose bounds, coverage and temporal resolve."""
import argparse
import ctypes as C
import hashlib
import json
from pathlib import Path
import tempfile
from unittest.mock import patch

import numpy as np

import prefix_history as base
from prefix_history import require, replace, build, glass, painting, VS, FS, U, I, P, B
from surface_motion import pose

HERE=Path(__file__).resolve().parent
SHADERS=HERE.parent/'shaders'
S=C.c_ssize_t
STRIDE=3328
ARRAY=0x8c1a
MODES=('camera','pose','candidate','settled')
ROI=np.s_[3:-3,22:106]


def temporal(source):
    # Reuse the current viewer's original camera rejection, grain,
    # neighbourhood clamp and Catmull-Rom weights. No files are patched.
    source=replace(source,'void main()', '''
layout(binding=12) uniform usampler2DArray motion;
layout(binding=13) uniform usampler2D currentBits;
layout(binding=14) uniform usampler2D previousBits;

bool historyMatches(vec2 u, ivec2 size, uint expected)
{
    ivec2 n = ivec2(u);
    vec2 d = u - vec2(n) - .5;
    ivec2 b = n - ivec2(lessThan(d, vec2(0)));
    bvec2 whole = lessThan(abs(d), vec2(1./64.));
    ivec2 lo = ivec2(whole.x ? n.x : b.x-1, whole.y ? n.y : b.y-1);
    ivec2 hi = ivec2(whole.x ? n.x : b.x+2, whole.y ? n.y : b.y+2);
    for (int j=lo.y; j<=hi.y; ++j)
    for (int i=lo.x; i<=hi.x; ++i)
        if (texelFetch(previousBits, clamp(ivec2(i,j),ivec2(0),size-1),0).r != expected)
            return false;
    return true;
}
void main()''')
    return replace(source,'float last_total = st_last_total(puv, size);','''
    uint bits = texelFetch(currentBits, px, 0).r;
    uvec2 q = uvec2(texelFetch(motion, ivec3(px,0),0).r, texelFetch(motion,ivec3(px,1),0).r);
    if ((bits & 0x80000000u) != 0u || (bits & 0xffffffu) == 0u ||
        any(equal(q,uvec2(0))) || any(equal(q,uvec2(0xffffffffu))))
    {
        write_out(cur,total,1.0);
        return;
    }
    vec2 lo = (vec2(q & 65535u) - 32768.) / 1024.;
    vec2 hi = (32768. - vec2(q >> 16)) / 1024.;
    vec2 offset = (hi + lo) * .5;
    slid_px = max(slid_px, length(hi - lo));
    puv = (vec2(px) + .5 + offset) / vec2(size);
    if (any(lessThan(puv,vec2(0))) || any(greaterThanEqual(puv,vec2(1))) ||
        !historyMatches(puv * vec2(size),size,bits))
    {
        write_out(cur,total,1.0);
        return;
    }
    float kind = texelFetch(alpha_st_mask, px, 0).r;
    if (kind > 0. && kind < .375)
    {
        vec2 phase = abs(offset - round(offset));
        weight = mix(weight, max(weight,1./3.),smoothstep(.02,.30,max(phase.x,phase.y)));
    }
    float last_total = st_last_total(puv, size);''')


class Trial(base.Trial):
    def __init__(self,width=128,height=32):
        class Source(base.Source):
            def read_text(self,**kwargs):
                source=super().read_text(**kwargs)
                return replace(source,'os.environ.get("STOCH_TEST_SIZE","64x32")',
                               repr(f'{width}x{height}'))

        with patch.object(base,'Source',Source):
            super().__init__()
        g=self.g
        self.w,self.h=width,height
        require((g['W'],g['H'])==(width,height),'viewport')
        with tempfile.TemporaryDirectory(prefix='m5-motion68-',dir=HERE.parents[2]/'.fixture-tmp/m01') as tmp:
            work=Path(tmp)
            vs=build(work,SHADERS/'pose_reconstruct_vertex.slang','drawSheet',[8],'vert',first_zero=True)
            cover=build(work,SHADERS/'pose_reconstruct_opacity.slang','recordSheet',[1,5],'frag')
            measure=build(work,SHADERS/'pose_reconstruct_measure.slang','posedMeasurement',
                          [0,1,2,3,4,6],'frag')
        require('early_fragment_tests' in cover and 'gl_SampleMaskIn' in cover,'opacity')
        def fragment(name):
            return replace(g[name],'in vec2 obj; in vec2 across;',
                           'layout(location=0) in vec2 obj; layout(location=1) in vec2 across;')
        g['pan_variant']=g['variant']=g['program'](
            [(VS,vs),(FS,fragment('PAN_VARIANT')),(FS,g['helper']),(FS,g['engine'])])
        g['pan_shade']=g['shade']=g['program']([(VS,vs),(FS,fragment('PAN_SHADE'))])
        g['counter']=g['program']([(VS,vs),(FS,cover)])
        self.measure['candidate']=prog=g['program']([(VS,g['screen_vertex']),(FS,measure)])
        g['use'](prog)
        for key,unit in [('accumulation',4),('transmission',5),('stochasticDepth',6),
                         ('opaqueDepth',11),('coverage',13),('ranges',12)]:
            loc=g['loc'](prog,(key+'_0').encode())
            require(loc>=0,key)
            g['uniform1i'](loc,unit)
        self.guarded=g['program']([(VS,g['screen_vertex']),
                                 (FS,temporal(g['viewer']('alphaStochasticResolveF.glsl'))),
                                 (FS,g['viewer']('stochasticResolveUtilF.glsl'))])
        fn=g['fn']
        self.ubo=U()
        fn('glCreateBuffers',None,I,P)(1,C.byref(self.ubo))
        fn('glNamedBufferStorage',None,U,S,P,U)(self.ubo,STRIDE*16,None,0x100)
        self.upload=fn('glNamedBufferSubData',None,U,S,S,P)
        bind_range=fn('glBindBufferRange',None,U,U,U,S,S)
        layer=g['pan_layer']
        def posed(program,z,*args,slope,**kwargs):
            bind_range(0x8a11,8,self.ubo,STRIDE*slope['row'],STRIDE)
            layer(program,z,*args,slope=slope,**kwargs)
        g['layer']=g['pan_layer']=posed
        g['slots']={}
        self.bind=fn('glBindTextureUnit',None,U,U)
        self.image=fn('glBindImageTexture',None,U,U,I,B,I,U,U)
        self.motion=U()
        fn('glCreateTextures',None,U,I,P)(ARRAY,1,C.byref(self.motion))
        fn('glTextureStorage3D',None,U,I,U,I,I,I)(self.motion,1,g['R32UI'],width,height,2)
        for pname in (g['MIN'],g['MAG']):
            fn('glTextureParameteri',None,U,U,I)(self.motion,pname,g['NEAREST'])
        self.image(1,self.motion,0,1,0,0x88ba,g['R32UI'])
        self.bits=[self.count,g['tex2d'](g['R32UI'],g['RED_INT'],g['UINT'])]
        self.empty=U(0xffffffff)
        self.histories={k:g['new_temporal']() for k in MODES}
        self.reset()
        require(not g['geterror'](),'initialization')

    def reset(self):
        for h in self.histories.values():
            h['valid']=False
        self.index=0
        self.previous={}
        self.g['set_opaque'](1.)

    def packets(self,layers,kind,t,last,fault=''):
        # Slots identify sheets across the two displays. Test the previous
        # pose against the bytes actually published, including the skin.
        data=np.zeros((len(layers),STRIDE//4),'f4')
        identities={}
        for i,(z,a,rgb,seed,glow,geo) in enumerate(layers):
            slot=i if i<3 else 3
            if fault=='duplicate' and i==1:
                slot=0
            geo['row']=i
            now,before=(pose(kind,k,i) for k in (t,last))
            for state in (now,before):
                state[4,0,0],state[4,1,1]=2/self.w,2/self.h
            if i==1 and fault=='stale_pose':
                before[1,0,3]+=1.
            identity=(seed,z,a,tuple(rgb),glow,geo['kind'],geo['period'],geo['phase'],tuple(geo['tdir']),
                      geo.get('angle'),tuple(geo.get('strips',())))
            valid=self.previous.get(i)==(identity,before.tobytes())
            identities[i]=(identity,now.tobytes())
            data[i,:4]=[self.w,self.h,z,slot]
            data[i,4:84]=now.ravel()
            data[i,84:164]=before.ravel()
            data[i,164:168]=[a,geo.get('angle',0.),geo['kind'],float(valid)]
            strips=geo.get('strips',())
            data[i,168:168+len(strips)]=strips
        if data.size:
            self.upload(self.ubo,0,data.nbytes,data.ctypes.data)
        # A conservative test for the fixed, known depth plane used only in
        # sequence(). A live viewer would need evidence for every material,
        # pose, resource and opaque-depth producer in the affected domain.
        self.unchanged=identities==self.previous and not fault
        self.previous=identities
        self.index^=1

    def draw(self,layers,mode,camera_dx=0,readback=True,stable_opaque=False):
        g=self.g
        h=self.histories[mode]
        g['collect']=mode!='camera'
        if g['collect']:
            # One current and one previous 3x8-bit visibility word. The
            # pose-only and reconstructed paths write identical metadata.
            g['barrier'](0x120)
            now=self.bits[self.index]
            self.clear(self.motion,0,g['RED_INT'],g['UINT'],C.byref(self.empty))
            self.clear(now,0,g['RED_INT'],g['UINT'],None)
            self.image(5,now,0,0,0,0x88ba,g['R32UI'])
            self.bind(12,self.motion)
            self.bind(13,now)
            self.bind(14,self.bits[self.index^1])
        g['current_prog']=self.measure['candidate' if mode in ('candidate','settled') else 'current']
        stable=mode=='settled' and stable_opaque and self.unchanged
        g['resolve_prog']=self.guarded if g['collect'] and not stable else self.resolve
        h['reproj']=g['pan_reproj']((camera_dx,0))
        g['stochastic'](layers,8,8,scene_rgba=painting.BG,temporal=h,readback=False)
        if not readback:
            return
        data=np.empty((self.h,self.w,4),'f4')
        g['readbuffer'](g['COLOR0'])
        g['readpixels'](0,0,self.w,self.h,g['RGBA'],g['FLOAT'],data.ctypes.data)
        rejected=self.texture(h['extra'][h['idx']],g['RGBA'],4)[...,1]
        require(not g['geterror']() and np.isfinite(data).all(),'draw')
        return data[:,:,:3],rejected

    def sequence(self,layers,kind):
        self.reset()
        g=self.g
        rows=[]
        for frame in range(1,57):
            t=min(16,max(0,frame-24))
            last=min(16,max(0,frame-25))
            g['TEMPORAL_FRAME'][0]=frame
            self.packets(layers,kind,t,last)
            ref=g['sorted_reference'](layers,painting.BG)
            camera_dx=.5*(t-last) if kind in ('subpixel','mixed') else 0
            rendered=[self.draw(layers,k,camera_dx,stable_opaque=True) for k in MODES]
            rows.append((ref[:,:,:3],rendered))
        return rows


def metrics(rows,roi=ROI):
    result={}
    for phase,r in [('still',rows[16:24]),('move',rows[24:40]),('stop',rows[-8:])]:
        ref=np.stack([a[roi] for a,b in r]).astype('f8')
        out=result[phase]={}
        for i,mode in enumerate(MODES):
            images=np.stack([b[i][0][roi] for a,b in r]).astype('f8')
            out[mode]=glass.metrics(images,ref)
            out[mode]['mean_left_out']=float(np.mean([b[i][1][roi] for a,b in r],dtype='f8'))
    return result


def transitions(trial):
    g=trial.g
    w,h=trial.w,trial.h
    yy,xx=np.indices((h,w))
    result={}
    for kind in ('still','rigid','mixed','rigged','middle','uncover','fractional','stale_pose',
                 'replaced','material','duplicate','overflow','prior_overflow','out_of_range','reset'):
        trial.reset()
        layers=g['pan_scene']('T3')
        if kind in ('uncover','fractional'):
            g['set_opaque'](1.,occluder=(w//2,.5))
        if kind=='prior_overflow':
            z,a,rgb,seed,glow,geo=layers[1]
            layers.append((z+.22,.001,rgb,seed+20,glow,dict(geo)))
        g['TEMPORAL_FRAME'][0]=7
        trial.packets(layers,'still',0,0)
        for mode in MODES:
            trial.draw(layers,mode)
        g['set_opaque'](1.)
        g['TEMPORAL_FRAME'][0]=8
        if kind in ('replaced','material'):
            z,a,rgb,seed,glow,geo=layers[1]
            if kind=='material':
                geo['phase']+=1
            else:
                layers[1]=(z,a,rgb,seed+20,glow,geo)
        elif kind=='overflow':
            z,a,rgb,seed,glow,geo=layers[1]
            layers.append((z+.22,.001,rgb,seed+20,glow,dict(geo)))
        elif kind=='prior_overflow':
            layers.pop()
        elif kind=='reset':
            for history in trial.histories.values():
                history['valid']=False
        move={'out_of_range':'rigid','fractional':'subpixel'}.get(kind,kind)
        trial.packets(layers,move,33 if kind=='out_of_range' else 1,0,kind)
        record=result[kind]={}
        for mode in MODES:
            _,left=trial.draw(layers,mode,.5 if kind in ('mixed','fractional') else 0.,
                              stable_opaque=kind not in ('uncover','fractional'))
            hist=trial.histories[mode]
            current=trial.texture(hist['cur'],g['RGBA'],4)
            resolved=trial.texture(hist['tex'][hist['idx']],g['RGBA'],4)
            equal=np.all(current==resolved,axis=-1)
            record[mode]=dict(discarded=int(np.sum(left==1)),current=int(equal.sum()))
            if mode=='camera':
                continue
            veto=np.ones_like(xx,dtype=bool)
            if kind in ('still','rigid','mixed','rigged'):
                veto=xx<0
            if kind in ('uncover','fractional'):
                # The last negative Catmull-Rom tap reaches across the boundary
                # even though both central bilinear weights see the same surface.
                veto=xx>=w//2-int(kind=='fractional')
            require(np.all((left==1)[veto]) and np.all(equal[veto]),(kind,mode,record))
            if mode=='pose' and np.any(~veto):
                require(np.any(left[~veto]<1) and np.any(~equal[~veto]),('no reuse',kind))
                if kind in ('uncover','fractional','still'):
                    require(np.all(left[~veto]==0),('over-rejection',kind))
        if kind in ('still','rigid','mixed','rigged','middle'):
            q=np.empty((2,h,w),'u4')
            g['barrier'](0x100)
            trial.read(trial.motion,0,g['RED_INT'],g['UINT'],q.nbytes,q.ctypes.data)
            lower=((q&65535).astype('i4')-32768)/1024
            upper=(32768-(q>>16).astype('i4'))/1024
            delta=1-2*(yy+.5)/h if kind=='rigged' else -float(kind!='still')
            wanted=np.zeros_like(lower)
            wanted[0]=delta
            error=np.abs(wanted-lower)
            if kind=='middle':
                wanted.fill(0)
            error=np.maximum(error,np.abs(wanted-upper))[:,2:-2,2:-2]
            record['max_motion_error_px']=float(np.max(error))
            require(error.max()<=1/1024,('pose error',kind,error.max()))
        if kind in ('replaced','material','stale_pose','middle','out_of_range'):
            require(record['camera']['discarded']==0,('lost control',kind))
        require(not g['geterror'](),'history controls')
        print(kind,*(record[k]['discarded'] for k in MODES),flush=True)
    return result


def compare(trial):
    g=trial.g
    results={}
    for name,layers,kind in [('rigid',g['pan_scene']('T3'),'rigid'),
                             ('rigged',g['pan_scene']('T3'),'rigged'),
                             ('mixed',g['pan_scene']('T3'),'mixed'),
                             ('middle',g['pan_scene']('T3'),'middle'),
                             ('painting',base.paint(g,2),'rigged'),
                             ('hair',g['pan_scene']('S10')[:3],'rigged'),
                             ('dense',g['pan_scene']('S10'),'rigged')]:
        frames=trial.sequence(layers,kind)
        row=results[name]=metrics(frames)
        if name=='painting':
            results['strong']=metrics(frames,np.s_[3:13,22:106])
            results['subtle']=metrics(frames,np.s_[19:29,22:106])
        print(name,*(round(row['move'][k][metric],5) for k in MODES[:3]
                      for metric in ('contrast_gain','rmse','step_rms')),
              'stop',*(round(row['stop'][k]['step_rms'],5) for k in MODES),flush=True)
    for name in ('rigid','rigged','mixed','middle','strong','subtle','hair'):
        m=results[name]['move']
        require(m['candidate']['contrast_gain']>.8 and m['candidate']['rmse']<m['camera']['rmse'],
                (name,m))
        require(m['candidate']['step_rms']<m['camera']['step_rms'],('step',name))
    for name in ('hair','dense'):
        m=results[name]['stop']
        require(m['settled']['step_rms']<1.01*m['camera']['step_rms'],('stop',name))
    return results


def timing(trial):
    g=trial.g
    fn=g['fn']
    gen=fn('glGenQueries',None,I,P)
    begin=fn('glBeginQuery',None,U,U)
    end=fn('glEndQuery',None,U)
    result=fn('glGetQueryObjectui64v',None,U,U,P)
    delete=fn('glDeleteQueries',None,I,P)
    warm,measured=12,36
    report={}
    for name,layers in [('paint',base.paint(g,2)),('glass',g['pan_scene']('T3')),
                         ('hair',g['pan_scene']('S10'))]:
        # The strip generator caps each batch at 160 quads. Centre this
        # finite lock on screen, retaining the original subpixel widths.
        if name=='hair':
            for *_,geo in layers:
                strips=geo['strips']
                dx=(trial.w-strips[0]-strips[-4])*.5
                strips[::4]=[x+dx for x in strips[::4]]
        trial.reset()
        sequence=MODES[:3]
        pending=[]
        for frame in range(warm+measured):
            g['TEMPORAL_FRAME'][0]=frame+1
            trial.packets(layers,'rigged',frame,max(0,frame-1))
            shift=frame%len(sequence)
            for mode in sequence[shift:]+sequence[:shift]:
                query=U()
                gen(1,C.byref(query))
                begin(0x88bf,query)
                trial.draw(layers,mode,readback=False)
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
        report[name]={k:dict(median_ms=float(np.median(v)),p95_ms=float(np.percentile(v,95)),ms=v)
                      for k,v in samples.items()}
        print(name,*(round(report[name][k]['median_ms'],4) for k in sequence),flush=True)
    return report


def provenance(g):
    shader=HERE.parents[2]/'indra/newview/app_settings/shaders/class1/deferred'
    files=[Path(__file__),glass.TEST,HERE/'prefix_history.py',HERE/'glass_painting.py',
           HERE/'glass_texture.py',HERE/'surface_motion.py',HERE/'transmission_test.py',
           SHADERS/'surface_motion.slang',SHADERS/'motion_atomic.slang',SHADERS/'alpha_measure.slang',
           SHADERS/'prefix_history.slang',*sorted(SHADERS.glob('pose_reconstruct_*.slang')),
           shader/'alphaStochasticResolveF.glsl',shader/'stochasticResolveUtilF.glsl',
           shader/'alphaStochasticCompositeF.glsl',shader/'alphaStochasticF.glsl',
           shader/'stochasticSampleF.glsl']
    return dict(spdx='GPL-3.0-or-later',gl=g['get_string'](0x1f02).decode(),
                card=g['get_string'](0x1f01).decode(),
                sources={p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in files})


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    parser.add_argument('--time',action='store_true')
    args=parser.parse_args()
    trial=Trial(1920,1080) if args.time else Trial()
    report=provenance(trial.g)
    if args.time:
        report.update(scope='Synthetic 1920 x 1080 x 8. GPU elapsed over full alpha including metadata '
                            'clear, depth spread, opacity, stochastic depth, shade, measure, history, '
                            'composite and glow. Excludes pose upload, sorted rendering and readbacks. '
                            '12 warm-up frames, 36 timed, rotating order. No viewer.',
                      timing=timing(trial))
        name='pose-reconstruct-time.json'
    else:
        report.update(scope='Synthetic 128 x 32 x 8. Sorted RGBA32F reference, linear RGB. Last 8 of 24 '
                            'stationary, all 16 moving, last 8 of 16 stopped frames. Current M5 and '
                            'camera resolve vs validated pose vs pose with prefix and partial reconstruction '
                            'vs reconstruction with static-domain reuse. No viewer.',
                      controls=transitions(trial),results=compare(trial))
        name='pose-reconstruct.json'
    if args.record:
        (HERE.parent/'evidence'/name).write_bytes((json.dumps(report,indent=2,allow_nan=False)+'\n').encode())
