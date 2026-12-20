# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare bounded reconstruction, current stochastic transparency and sorted alpha."""
import argparse
import ctypes as C
import hashlib
import json
from itertools import permutations
from pathlib import Path
import tempfile
from unittest.mock import patch

import numpy as np

import glass_painting as painting
import glass_texture as glass
from transmission_test import build

HERE = Path(__file__).resolve().parent
SHADER = HERE.parent/'shaders/prefix_history.slang'
W, H = 128, 32
STILL, PAN, STOP = 24, 12, 32
CROP = np.s_[3:-3, 22:106]
VS, FS = 0x8b31, 0x8b30
U, I, P = C.c_uint, C.c_int, C.c_void_p
B = C.c_ubyte


def require(cond, message):
    if not cond:
        raise AssertionError(message)


def replace(source, old, new):
    require(source.count(old)==1, 'harness changed '+old)
    return source.replace(old,new)


class Source(painting.Fixture):
    def read_text(self, **kw):
        source=super().read_text(**kw)
        # Keep the original hair and patterned glass controls as well as Chapter 64.
        source=replace(source,'period < 0.0 ? 1.0 :', '''period > 0.0 ?
            0.55 + 0.45 * sin(6.2831853 * dot(obj, tdir) / period + phase) :
            period == -1.0 ? 1.0 :''')
        source=replace(source,'obj.x / period + .3','obj.x / -period + .3')
        # The trial counts opacity in the existing draw. Depth, shade, measure
        # and temporal programs keep their own bindings and sample masks.
        source=replace(source,'poly(1,seed);layer(V,z,a,seed=seed,slope=slope)\n    bits=[]',
                       'poly(1,seed);layer(counter if collect else V,z,a,seed=seed,slope=slope)\n    bits=[]')
        source=replace(source,"_t=timed('measure');_t.__enter__()",
                       "if collect: barrier(0x28)\n        _t=timed('measure');_t.__enter__()")
        source=replace(source,"g=slope;use(prog)","""g=slope;use(prog)
    if prog==counter: uniform1i(loc(prog,b'cover_slot'),slots.get(seed,3))""")
        return source


class Trial:
    def __init__(self):
        with patch.object(glass,'TEST',Source()):
            ns=self.g=glass.harness()
        with tempfile.TemporaryDirectory(dir=HERE.parents[2]/'.fixture-tmp/m01') as tmp:
            count=build(Path(tmp),SHADER,'coverOpacity',[5],'frag')
            measure=build(Path(tmp),SHADER,'prefixMeasurement',[0,1,2,3,4],'frag')
            stable=build(Path(tmp),SHADER,'stableMeasurement',[0,1,2,3,4],'frag')
            partial=build(Path(tmp),SHADER,'partialMeasurement',[0,1,2,3],'frag')
            baseline=build(Path(tmp),SHADER,'current',[0,1,2,3],'frag')
        require('early_fragment_tests' in count and 'gl_SampleMaskIn' in count,'sample mask')
        vertex=replace(ns['PAN_VS'],'#version 420','''#version 460
uniform float test_alpha;
uniform int cover_slot;
layout(location=3) flat out uint slot;
layout(location=2) flat out float opacity;''')
        vertex=replace(vertex,'obj = p;', 'slot=uint(cover_slot); opacity=test_alpha; obj = p;')
        ns['counter']=ns['program']([(VS,vertex),(FS,count)])
        self.measure={}
        for name,source in [('prefix',measure),('stable',stable),('current',baseline),('partial',partial)]:
            p=self.measure[name]=ns['program']([(VS,ns['screen_vertex']),(FS,source)])
            ns['use'](p)
            for key,unit in [('accumulation',4),('transmission',5),('stochasticDepth',6),
                             ('opaqueDepth',11),('coverage',21)]:
                if key=='coverage' and name not in ('prefix','stable'):
                    continue
                loc=ns['loc'](p,(key+'_0').encode())
                require(loc>=0,key)
                ns['uniform1i'](loc,unit)
        # Retain exactly the production measurement for the controls.
        self.measure['viewer']=ns['current_prog']
        ns['barrier']=ns['fn']('glMemoryBarrier',None,U)
        self.clear=ns['fn']('glClearTexImage',None,U,I,U,U,P)
        self.read=ns['fn']('glGetTextureImage',None,U,I,U,U,I,P)
        self.count=ns['tex2d'](ns['R32UI'],ns['RED_INT'],ns['UINT'])
        ns['fn']('glBindImageTexture',None,U,U,I,B,I,U,U)(5,self.count,0,0,0,0x88ba,ns['R32UI'])
        self.resolve=ns['resolve_prog']
        # A partial pixel meets slightly different edges after subpixel
        # resampling. Reduce the recursive blur there. An integer pan has
        # no repeated interpolation. Keep all existing rejection tests.
        original=ns['viewer']('alphaStochasticResolveF.glsl')
        candidate=replace(original,'    vec4 old = stoch_history_catmull_rom', '''
    float kind = texelFetch(alpha_st_mask, px, 0).r;
    if (kind > 0.0 && kind < .375)
    {
        vec2 shift = puv * vec2(size) - .5;
        vec2 phase = abs(shift - round(shift));
        float fractional = smoothstep(.02, .30, max(phase.x,phase.y));
        weight = mix(weight, max(weight, 1.0/3.0), fractional);
    }
    vec4 old = stoch_history_catmull_rom''')
        self.adaptive=ns['program']([(VS,ns['screen_vertex']),(FS,candidate),
                                     (FS,ns['viewer']('stochasticResolveUtilF.glsl'))])
        require(not ns['geterror'](),'initialization')

    def texture(self,texture,format=0x1903,channels=1):
        a=np.empty((H,W,channels),'f4')
        self.read(texture,0,format,0x1406,a.nbytes,a.ctypes.data)
        return a

    def frame(self,layers,mode,history,delta,adaptive=True,slots=None):
        ns=self.g
        ns['collect']=mode in ('prefix','unslotted','persistent')
        ns['slots']={a[3]:4 for a in layers} if mode=='unslotted' else (
            {a[3]:i for i,a in enumerate(layers[:3])} if slots is None else slots)
        if ns['collect']:
            ns['barrier'](0x120)
            self.clear(self.count,0,ns['RED_INT'],ns['UINT'],None)
            ns['bind_unit'](21,ns['TEX2D'],self.count)
        # A known pan is global in this trial. Never infer object movement
        # from a stationary camera. The untracked trial exercises that limit.
        moving=history['valid'] and max(map(abs,delta))>=1/64
        if ns['collect']:
            program='prefix' if moving or mode=='persistent' else 'stable'
        else:
            program='current' if mode=='partial' and not moving else mode
        ns['current_prog']=self.measure[program]
        ns['resolve_prog']=self.adaptive if mode not in ('current','viewer') and adaptive else self.resolve
        history['reproj']=ns['pan_reproj'](delta)
        ns['stochastic'](layers,8,8,scene_rgba=painting.BG,temporal=history,readback=False)
        image=np.empty((H,W,4),'f4')
        ns['readbuffer'](ns['COLOR0'])
        ns['readpixels'](0,0,W,H,ns['RGBA'],ns['FLOAT'],image.ctypes.data)
        mask=self.texture(history['mask'])[...,0]
        require(not ns['geterror']() and np.isfinite(image).all(),'draw or read')
        return image,mask

    def sequence(self,layers,delta=(.5,0.),track=True,controls=False):
        ns=self.g
        modes=('current','prefix')+tuple(controls or ())
        histories={k:ns['new_temporal']() for k in modes}
        frames={k:[] for k in ('sorted',*histories)}
        tags=[]
        for frame in range(1,STILL+PAN+STOP+1):
            moving=STILL<frame<=STILL+PAN
            ns['TEMPORAL_FRAME'][0]=frame
            ns['PAN'][0]=tuple(x*min(PAN,max(0,frame-STILL)) for x in delta)
            frames['sorted'].append(ns['sorted_reference'](layers,painting.BG))
            for mode,h in histories.items():
                image,tag=self.frame(layers,'prefix' if mode=='fixed' else mode,h,
                                     delta if moving and track else (0.,0.),mode!='fixed')
                frames[mode].append(image)
                if mode=='prefix':
                    tags.append(tag)
        return {k:np.stack(v)[...,:3].astype('f8') for k,v in frames.items()},np.stack(tags)


def paint(ns,panes=1,opacity=1.):
    def layer(z,a,rgb,period,seed):
        return ns['L'](z,a,rgb,seed=seed,slope=dict(kind=0,period=period,tdir=(1.,0.),phase=0.))
    return [layer(.3,.23,(.85,.9,1.),-1.,5),layer(.45,.17,(.2,.25,.3),-1.,6)][:panes]+[
            layer(.6,opacity,(1.,.85,.7),-3.,77)]


def metrics(frames,tags,roi):
    clips={k:a[(slice(None),)+roi] for k,a in frames.items()}
    reference=clips.pop('sorted')
    mask=tags[(slice(None),)+roi]
    end=STILL+PAN
    report={}
    for phase,r in [('still',slice(STILL-8,STILL)),('pan',slice(end-4,end)),('stop',slice(-8,None))]:
        row=report[phase]={name:glass.metrics(a[r],reference[r]) for name,a in clips.items()}
        solved=(mask[r]>.375)&(mask[r]<1.)
        row['solved']=float(solved.mean())
        error=clips['prefix'][r]-reference[r]
        if solved.any():
            row['solved_rmse']=glass.rms(error[solved])
            row['largest_solved_error']=float(np.abs(error[solved]).max())
        if not solved.all():
            row['remaining_rmse']=glass.rms(error[~solved])
        row['partial_pixels']=float(((mask[r]>0)&(mask[r]<.375)).mean())
    window=end+np.array([1,4,8,16,32])-1
    pattern=reference[window]-reference[window].mean(axis=(1,2),keepdims=True)
    power=np.mean(pattern**2,axis=(1,2,3))
    report['stop_gains']={k:(np.mean(a[window]*pattern,axis=(1,2,3))/power).tolist()
                          for k,a in clips.items()}
    return report


def checks(trial):
    ns=trial.g
    ns['PAN'][0]=(0.,0.)
    ns['TEMPORAL_FRAME'][0]=11
    h=ns['new_temporal']()

    def once(layers,mode='prefix',reset=True):
        if reset:
            h['valid']=False
        image,mask=trial.frame(layers,mode,h,(0.,0.))
        return image,(mask>.375)&(mask<1.)

    def require_current(roi):
        i=h['idx']
        new=trial.texture(h['cur'],ns['RGBA'],4)[roi]
        hist=trial.texture(h['tex'][i],ns['RGBA'],4)[roi]
        rejected=trial.texture(h['extra'][i],ns['RGBA'],4)[roi][...,1]
        require(np.all(rejected==1) and np.array_equal(new,hist),'stale history')
        return int(rejected.size)

    a,b=paint(ns)
    triple=paint(ns,2)
    report={}
    for k,layers in [('single',[a]),('hidden_tail',[(a[0],1.,*a[2:]),b]),
                     ('coincident',[a,(a[0],*b[1:])]),
                     ('weak',[(a[0],.001,*a[2:]),b]),
                     ('invalid_rgb',[(a[0],a[1],(float('nan'),0.,1.),*a[3:]),b]),
                     ('over_budget',ns['pan_scene']('Q10'))]:
        viewer,_=once(layers,'viewer')
        base,_=once(layers,'current')
        test,solved=once(layers)
        require(not solved.any() and np.array_equal(viewer,base) and np.array_equal(test,base),
                'fallback changed '+k)
        report[k]=int(solved.size)
    report['permutations']=[]
    # One missing slot, one duplicated sheet, two different sheets sharing
    # the same slot. A producer must never alias disjoint masks this way.
    for label,seq,slots in [('unassigned',[a,b],{}),('duplicate',[a,a,b],{5:0,77:1}),
                            ('slot_conflict',[a,b],{5:0,77:0})]:
        h['valid']=False
        _,mask=trial.frame(seq,'prefix',h,(0.,0.),slots=slots)
        require(not np.any((mask>.375)&(mask<1.)),'accepted '+label)
        report[label]=int(mask.size)
    ref=ns['sorted_reference'](triple,painting.BG)
    for seq in permutations(triple):
        image,solved=once(seq)
        require(solved.mean()>.7,'insufficient fully observed stacks')
        error=float(abs(image[solved,:3]-ref[solved,:3]).max())
        require(error<.004,'alpha order error')
        report['permutations'].append(dict(solved=int(solved.sum()),max_error=error))

    # Disocclusion on a sharp opaque boundary. Use the dense control so
    # rejection exercises the history pass even when few layers are visible.
    ns['set_opaque'](1.,occluder=(W//2,.55))
    _,solved=once([a,b])
    require(not solved[:,W//2:].any() and solved[:,:W//2].any(),'opaque depth ignored')
    dense=ns['pan_scene']('Q10')
    once(dense)
    ns['set_opaque'](1.)
    once(dense,reset=False)
    report['disoccluded']=require_current(np.s_[:,W//2:])
    once(ns['pan_scene']('T3'),reset=False)
    report['opacity_change']=require_current(np.s_[:,:])
    once(ns['pan_scene']('S10'))
    report['history_reset']=require_current(np.s_[:,:])
    once([],reset=False)
    report['empty_after_hair']=require_current(np.s_[:,:])
    require(not ns['geterror'](),'rejection checks')
    return report


def evaluate():
    trial=Trial()
    ns=trial.g
    controls=checks(trial)
    print('Rejection checks passed',flush=True)
    results={}
    cases=[('paint1',paint(ns)),('paint2',paint(ns,2)),('blend098',paint(ns,2,.98)),
           ('glass',ns['pan_scene']('T3')),('dense',ns['pan_scene']('Q10')),
           ('hair',ns['pan_scene']('S10'))]
    for name,layers in cases:
        extra={'paint1':('partial','unslotted'),'paint2':('unslotted',),
               'hair':('partial','fixed','persistent')}
        frames,tags=trial.sequence(layers,controls=extra.get(name))
        rois={'':CROP}
        if name.startswith(('paint','blend')):
            rois={'_strong':np.s_[3:13,22:106],'_subtle':np.s_[19:29,22:106]}
        for band,roi in rois.items():
            row=results[name+band]=metrics(frames,tags,roi)
            for phase in ('pan','stop'):
                m=row[phase]
                print(name+band,phase,round(m['solved'],3),
                      *(round(m[mode][key],5) for mode in ('current','prefix')
                        for key in ('contrast_gain','rmse','step_rms')),flush=True)
    for label,delta in [('slow',(.05,0.)),('quarter',(.25,0.)),('integer',(1.,0.)),
                        ('diagonal',(1.3,.7)),('untracked',(.5,0.))]:
        frames,tags=trial.sequence(ns['pan_scene']('S10'),delta,track=label!='untracked')
        row=results['hair_'+label]=metrics(frames,tags,CROP)
        m=row['pan']
        print(label,*(round(m[mode][key],5) for mode in ('current','prefix')
                        for key in ('contrast_gain','rmse','step_rms')),flush=True)
    # Move a single bright layer through successively deeper positions in
    # the ten-layer strip stack. A correction that stays on while stopped
    # can lower step RMS while introducing a persistent intensity error.
    for i in (1,2,3):
        layers=[(z,a,(3.,2.4,1.8) if j==i else (.07,.03,.01),seed,glow,slope)
                for j,(z,a,rgb,seed,glow,slope) in enumerate(ns['pan_scene']('S10'))]
        frames,tags=trial.sequence(layers,controls=('persistent',))
        row=results['highlight_layer_'+str(i+1)]=metrics(frames,tags,CROP)
        for phase in ('pan','stop'):
            m=row[phase]
            print('highlight',i+1,phase,
                  *(round(m[mode][key],6) for mode in ('current','prefix','persistent')
                    for key in ('rmse','step_rms')),flush=True)
            for key in ('rmse','step_rms'):
                limit=1.01 if phase=='stop' else 1.
                require(m['prefix'][key]<limit*m['current'][key],'highlight '+key)
    for key in ('paint1_strong','paint2_strong','paint1_subtle','paint2_subtle','blend098_subtle'):
        row=results[key]['pan']
        require(row['prefix']['contrast_gain']>.8 and row['prefix']['rmse']<row['current']['rmse'],
                'moving painting detail '+key)
    edge=results['paint1_subtle']['pan']
    require(edge['solved']>.99 and edge['prefix']['step_p99']<edge['current']['step_p99']
            and edge['prefix']['step_p99']<edge['unslotted']['step_p99'],'seam reconstruction')
    for key in ('paint1_subtle','paint2_subtle'):
        row=results[key]['stop']
        require(row['prefix']['contrast_gain']>.9 and row['prefix']['step_rms']<=row['current']['step_rms'],
                'stationary painting '+key)
    for key in ('hair','hair_quarter','hair_diagonal'):
        row=results[key]['pan']
        require(all(row['prefix'][k]<row['current'][k] for k in ('rmse','step_rms')),
                'hair temporal noise '+key)
    require(results['hair_untracked']['pan']['partial_pixels']==0,'untracked motion')
    source=HERE.parents[2]/'indra/newview/app_settings/shaders/class1/deferred'
    files=[SHADER,SHADER.parent/'alpha_measure.slang',glass.TEST,HERE/'glass_painting.py',
           HERE/'glass_texture.py',Path(__file__),source/'alphaStochasticResolveF.glsl',
           source/'stochasticResolveUtilF.glsl',source/'alphaStochasticCompositeF.glsl',
           source/'alphaStochasticF.glsl',source/'stochasticSampleF.glsl']
    return dict(spdx='GPL-3.0-or-later',gl=ns['get_string'](0x1f02).decode(),
                card=ns['get_string'](0x1f01).decode(),
                sources={p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in files},
                scope='Synthetic eight-sample 128 x 32. 24 still, 12 moving, 32 stopped. '
                      'Linear RGB against sorted RGBA32F. Last 8/4/8 frames respectively. '
                      'Stop gains at frames 1,4,8,16,32. Prefix includes partial adjustment. '
                      'Fixed omits adaptive temporal weight. Partial omits prefix solve and coverage. '
                      'Persistent applies the partial correction even while stationary. '
                      'Unslotted rejects triangle seams instead of combining masks per sheet. '
                      'Current uses M5 measurement and viewer history. No viewer run or GPU timing.',
                controls=controls,results=results)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    report=evaluate()
    if args.record:
        (HERE.parent/'evidence/prefix-history.json').write_bytes(
            (json.dumps(report,indent=2,allow_nan=False)+'\n').encode('ascii'))
