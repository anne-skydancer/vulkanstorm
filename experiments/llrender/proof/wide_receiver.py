# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the native projector receiver against light-space analytic rays."""
import argparse
import ctypes as C
import json
import os
from pathlib import Path
import runpy
import subprocess
import tempfile
from unittest.mock import patch

import numpy as np

from light_subjects import REPO, SCRATCH
from material_family import COLOUR, FBO, FLOAT, I, P, RGBA, RGBA32F, TEX, U, digest
from mixed_seam import (ARRAY, D32F, DEPTH, FAR, NEAR, PITCH, R32UI, RADIUS, RED_INT,
                        SHADERS, SIDE, UINT, expected)
from transmission_test import build
from vectors import check


ROOT = SHADERS.parent
OUT = ROOT/'evidence/wide-receiver.json'
APEX = np.array([.25,-.5,.125])
# World rows for projector right, up and forward. Identity in the viewer
# convention looks along -Z. The second transform has yaw, roll and pitch.
POSES = {'aligned':np.diag([1.,1.,-1.]),
         'rotated':np.array([[.8,.6,0],[-.48,.64,.6],[-.36,.48,-.8]])}
# Consecutive doubles on opposite sides of the layout decision pack to
# identical float cone slopes. The physical face scale distinguishes them.
LAYOUTS = {'narrow':(.93,.72,1),'threshold':(1.05,.72,1),
           'above':(float(np.nextafter(1.05,2.)),.72,7),
           'horizontal':(2.4,.72,7),'vertical':(.72,2.4,25),
           'both':(2.4,1.66,31),'secondary':(1.04,2.4,31)}
HOST = """
#include "gl46/moving_depth.h"
#include <iomanip>
int main() {
    using namespace render;
    light_work::Projection p;
    std::cout << std::setprecision(9);
    while (std::cin >> p.tanX >> p.tanY >> p.nearDepth >> p.farDepth) {
        for (auto v:{&p.apex,&p.right,&p.up,&p.forward})
            for (double& x:*v) std::cin >> x;
        const auto mask=light_work::layout(true,p);
        light_work::Fixed l{0,1,{},p,{p,mask},{}};
        l.demand.faces=mask;
        std::cout << unsigned(mask);
        for (unsigned j=0;j<6;j++)
            for (const auto& row:gl46::MovingDepth::rows(l,j))
                for (float x:row) std::cout << " " << x;
        std::cout << "\\n";
    }
}
"""
ENTRY = """
[shader("fragment")]
float4 projectorProbe(float4 clip:SV_Position):SV_Target {
    float3 p=baseMap.Load(int3(int2(clip.xy),0)).xyz;
    Sampled s;
    s.base=float4(1,1,1,0);
    s.spec=0;
    s.frame=float4(0,0,0,.34);
    s.normal=normalize(view.lamps[0].faces[0].apex.xyz-p);
    s.emission=0;
    s.opacity=1;
    float2 coverage;
    float3 light=illuminateAt(view.lamps[0],fixedA,movingA,p,s.normal,s,coverage,int2(view.sizeScale.xy));
    return float4(coverage,light.rg);
}
"""


def host(tmp):
    source = tmp/'pack.cpp'
    source.write_text(HOST,encoding='utf-8')
    exe = tmp/'pack.exe'
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-Wno-cast-function-type',
                    '-I',ROOT,source,'-lopengl32','-lgdi32','-luser32','-o',exe],cwd=tmp,check=True)
    queries = {(pose,name):[tx,ty,NEAR,FAR,*APEX,*axes.flat]
               for pose,axes in POSES.items() for name,(tx,ty,_) in LAYOUTS.items()}
    data = ''.join(' '.join(map(str,row))+'\n' for row in queries.values())
    lines = subprocess.check_output([exe],cwd=tmp,input=data,text=True).splitlines()
    packed = {}
    for key,line in zip(queries,lines,strict=True):
        fields = np.fromstring(line,sep=' ',dtype=np.float32)
        check(fields[0]==LAYOUTS[key[1]][2],'layout drift',key,fields[0])
        packed[key] = fields[1:].reshape(24,4)
    return packed


def shaders(tmp):
    for name in ('local_response','cubic_filter','pbr_response','material_response'):
        (tmp/(name+'.slang')).write_bytes((SHADERS/(name+'.slang')).read_bytes())
    src = (SHADERS/'mixed_world.slang').read_text(encoding='utf-8')
    # Retain the native module through the original screen vertex entry.
    # Independent image passes appended later have no role in this probe.
    src = src[:src.index('\n}',src.index('float4 screenVertex('))+2]+ENTRY
    path = tmp/'receiver.slang'
    path.write_text(src,encoding='utf-8')
    vertex = build(tmp,path,'screenVertex',[],'vert',fullscreen=True)
    def fragment(code):
        path.write_text(code,encoding='utf-8')
        return build(tmp,path,'projectorProbe',[0,4,6,7,8,9],'frag',spirv_capability='spvImageGatherExtended')
    actual = fragment(src)
    check(actual.count('textureGather(')==5,'expected one fixed and four moving reads')
    controls = []
    for before,after in [('bool wide=spot &&','bool wide=false &&'),
                         ('q.xy/(z*light.cone.xy)','q.xy/(axial*light.cone.xy)')]:
        check(src.count(before)==1,'update projector control',before)
        controls.append(fragment(src.replace(before,after)))
    # Expose the normally unused visibility output from the colour-only
    # specialization as a witness that out-of-range glass bypasses both maps.
    glass = fragment(src.replace('light=illuminateAt(', 'light=illuminateAt<true>('))
    check(glass.count('textureGather(')==5,'glass must still shade in-range receivers')
    return vertex,actual,*controls,glass


def queries():
    # Exact face ties, half-texel neighbours, off-axis rays inside and
    # outside the aperture and two rows behind the front near plane.
    a = [.18,.47,.68,.82,.97,1-1/SIDE,1,1+1/SIDE,1.021,1.065,1.19,1.32,1.56,1.93,2.55]
    slopes = np.array([-x for x in a[::-1]]+[0]+a)
    x,y = np.meshgrid(slopes,slopes)
    rows = np.stack([x,y,np.ones_like(x)],axis=-1)
    centre = rows[len(a):len(a)+1]
    return np.concatenate([2*rows,-2*centre,.035*centre])


def slide():
    y,x = np.mgrid[:13,:17]
    return np.stack([.12+.05*x,.16+.06*y,np.ones_like(x),.6+.1*((x+2*y)%5)],axis=-1).astype(np.float32)


def pages(label,mask):
    # Missing layers contain the opposite visibility in the poison case.
    # Read a separate pattern for asymmetric face and guard orientation.
    f,y,x = np.ogrid[:6,:PITCH,:PITCH]
    blocked = lambda z: FAR*(1-NEAR/z)/(FAR-NEAR)
    depth = np.ones((6,PITCH,PITCH),np.float32)
    votes = np.zeros_like(depth,np.uint32)
    second = 12.
    if label=='poison':
        missing = [k for k in range(6) if not mask&(1<<k)]
        depth[missing] = blocked(.25)
        votes[missing] = 8
    elif label=='closed':
        depth.fill(blocked(.25))
        votes.fill(8)
    elif label=='axial':
        depth.fill(blocked(2.17))
        votes.fill(2)
        second = 2.25
    elif label=='pattern':
        depth[:] = np.where((2*x+3*y+f)%7<3,1,blocked(.25))
        votes[:] = (x+y*5+2*f)%9
        votes[(x+2*y+f)%5!=0] = 0
    else:
        check(label=='open','unknown case')
    words = (votes<<24)|((8-votes)<<28)|round(4095*.5/FAR)|(round(4095*second/FAR)<<12)
    return depth,words


def reference(v,cone,mask,label,depth,words,enabled):
    # Analytic local rays, independent of both packed world axes and GPU face
    # selection. The slide always uses the front depth, including on side faces.
    z = v[...,2]
    offset = v[...,:2]/(z[...,None]*cone)
    valid = (z>NEAR)&(abs(offset)<=1).all(axis=2)
    uv = .5+.5*offset
    image = slide().astype(float)
    ij = np.clip(np.floor(uv*[17,13]),0,[16,12]).astype(int)
    sample = image[ij[...,1],ij[...,0]]
    tint = ((sample[...,:2]+.055)/1.055)**2.4*sample[...,3:]
    weight = np.clip(2*(1-abs(offset).max(axis=-1)),0,1)
    gain = 2*np.square((1-np.linalg.norm(v,axis=-1)/RADIUS)*weight)
    gain[~valid] = 0
    coverage = np.ones_like(offset)
    if label=='closed':
        coverage[valid] = 0
    elif label=='axial':
        axial = z if mask==1 else abs(v).max(axis=-1)
        # Slopes are separated from the depth transition by more than
        # the receiver bias, plane compensation and the full soft ramp.
        coverage[valid,0] = axial[valid]<2.17
        coverage[valid,1] = .75*(axial[valid]<2.25)
    elif label=='pattern':
        local = v.copy()
        local[...,2] *= -1
        if mask==1:
            local[...,:2] /= cone
        local[~valid] = [0,0,-2]
        coverage[valid] = expected(local,depth,words,enabled)[valid,:2]
    for i,active in enumerate(enabled):
        if not active:
            coverage[...,i] = 1
    return np.concatenate([coverage,tint*(gain*coverage.prod(axis=2))[...,None]],axis=-1),valid


def setup(ctx,stages,h,w):
    fn = ctx['fn']
    programs = [ctx['program']([(0x8B31,stages[0]),(0x8B30,frag)]) for frag in stages[1:]]
    vao,fb,ubo = U(),U(),U()
    fn('glCreateVertexArrays',None,I,P)(1,C.byref(vao))
    fn('glBindVertexArray',None,U)(vao)
    fn('glCreateFramebuffers',None,I,P)(1,C.byref(fb))
    fn('glBindFramebuffer',None,U,U)(FBO,fb)
    fn('glCreateBuffers',None,I,P)(1,C.byref(ubo))
    fn('glBindBufferBase',None,U,U,U)(0x8A11,7,ubo)
    tex,arr = (U*3)(),(U*2)()
    fn('glCreateTextures',None,U,I,P)(TEX,3,tex)
    fn('glCreateTextures',None,U,I,P)(ARRAY,2,arr)
    image = slide()
    for i,t in enumerate(tex):
        size = image.shape[1::-1] if i==1 else (w,h)
        fn('glTextureStorage2D',None,U,I,U,I,I)(t,1,RGBA32F,*size)
    put = fn('glTextureSubImage2D',None,U,I,I,I,I,I,U,U,P)
    put(tex[1],0,0,0,*image.shape[1::-1],RGBA,FLOAT,image.ctypes.data)
    for t,fmt in zip(arr,(D32F,R32UI)):
        fn('glTextureStorage3D',None,U,I,U,I,I,I)(t,1,fmt,PITCH,PITCH,8)
    for slot,t in ((0,tex[0]),(6,tex[1]),(8,tex[1]),(4,arr[0]),(9,arr[1])):
        for key in (0x2800,0x2801):
            fn('glTextureParameteri',None,U,U,I)(t,key,0x2600)
        fn('glBindTextureUnit',None,U,U)(slot,t)
    fn('glNamedFramebufferTexture',None,U,U,U,I)(fb,COLOUR,tex[2],0)
    check(fn('glCheckFramebufferStatus',U,U)(FBO)==0x8CD5,'FBO')
    fn('glViewport',None,I,I,I,I)(0,0,w,h)

    def upload(params,points,depth,words):
        put(tex[0],0,0,0,w,h,RGBA,FLOAT,points.ctypes.data)
        # Poison both the leading and trailing slots of the two arrays.
        clear = fn('glClearTexImage',None,U,I,U,U,P)
        clear(arr[0],0,DEPTH,FLOAT,C.byref(C.c_float(0)))
        clear(arr[1],0,RED_INT,UINT,C.byref(U(8<<24)))
        fixed,moving = map(int,params[1,:2])
        send = fn('glTextureSubImage3D',None,U,I,I,I,I,I,I,I,U,U,P)
        send(arr[0],0,0,0,fixed,PITCH,PITCH,6,DEPTH,FLOAT,depth.ctypes.data)
        send(arr[1],0,0,0,moving,PITCH,PITCH,6,RED_INT,UINT,words.ctypes.data)
        def draw(enabled,control=0):
            params[2,2:] = enabled
            fn('glNamedBufferData',None,U,C.c_ssize_t,P,U)(ubo,params.nbytes,params.ctypes.data,0x88E8)
            ctx['use'](programs[control])
            fn('glDrawArrays',None,U,I,I)(4,0,3)
            out = np.empty_like(points)
            fn('glReadPixels',None,I,I,I,I,U,U,P)(0,0,w,h,RGBA,FLOAT,out.ctypes.data)
            check(ctx['gl'].glGetError()==0 and np.isfinite(out).all(),'draw')
            return out
        return draw
    return upload


def glass_range(ctx,stages,packed):
    # Range is measured from the photometric centre, half a unit in front
    # of the projection apex. Its two-unit radius ends exactly at z=2.5.
    z = np.array([1.,1.5,2.,2.25,2.5,2.75,3.,4.],np.float32)
    inside = z<2.5
    upload = setup(ctx,stages,1,len(z))
    points = np.ones((1,len(z),4),np.float32)
    points[0,:,:3] = APEX
    points[0,:,2] -= z
    params = np.zeros((9+27*2,4),np.float32)
    params[0,:3] = [.5,.8,4.5]
    params[1,:2] = [1,2]
    params[33] = [*APEX,2]
    params[33,2] -= .5
    params[34,:3] = 1
    comparisons = 0
    for kind in ('point','narrow','both'):
        layout = 'both' if kind=='point' else kind
        params[9:33] = packed['aligned',layout]
        params[35] = [0,0,0,0] if kind=='point' else [*LAYOUTS[kind][:2],1,.2]
        for label in ('open','closed'):
            draw = upload(params,points,*pages(label,63))
            original,glass = draw((1,1))[0],draw((1,1),3)[0]
            check(np.array_equal(original[:,2:],glass[:,2:]),'glass colour changed',kind,label)
            check(np.array_equal(original[inside],glass[inside]),'glass range too short',kind,label)
            check((original[~inside,2:]==0).all() and (glass[~inside,:2]==1).all(),
                  'glass did not bypass outside range',kind,label)
            if label=='open':
                check((original[inside,2:]>0).all(),'inactive glass lamp',kind)
            else:
                check((original[:,:2]==0).all(),'lost diagnostic coverage',kind)
            comparisons+=len(z)
    return dict(colour_comparisons=comparisons, mismatches=0,
                radius=2, apex_offset=.5, boundary_depth=2.5)


def gpu(ctx,stages,packed):
    initial = queries()
    h,w,_ = initial.shape
    upload = setup(ctx,stages,h,w)
    params = np.zeros((9+27*2,4),np.float32)
    params[0,:3] = [.5,.8,4.5]
    params[33] = [*APEX,RADIUS]
    params[34,:3] = 1
    errors,results = {},{}
    draws = 0
    for (pose,name),rows in packed.items():
        tx,ty,mask = LAYOUTS[name]
        params[1,:2] = (1,2) if pose=='rotated' else (0,0)
        params[9:33] = rows
        params[35] = [tx,ty,1,0]
        cone = params[35,:2].astype(float)
        for label in ('open','poison','closed','axial','pattern'):
            v = initial.copy()
            if pose=='rotated' and label=='pattern':
                # Perfectly equal dot products may select either valid face
                # after rotation. Nudge only the discontinuous pattern probe.
                v[...,0] *= 1.0003
                v[...,1] *= .9997
            points = np.ones((h,w,4),np.float32)
            points[...,:3] = APEX+v@POSES[pose]
            depth,words = pages(label,mask)
            draw = upload(params,points,depth,words)
            switches = [(1,1),(1,0),(0,1),(0,0)] if label=='pattern' else [(1,1)]
            for enabled in switches:
                actual = draw(enabled)
                draws += 1
                truth,valid = reference(v,cone,mask,label,depth,words,enabled)
                err = abs(actual-truth)
                worst = np.unravel_index(err.argmax(),err.shape)
                check(err.max() <= (2e-4 if label=='pattern' else 1e-6),
                      pose,name,label,enabled,err.max(),v[worst[:2]],actual[worst[:2]],truth[worst[:2]])
                errors[label] = max(errors.get(label,0.),float(err.max()))
                side = valid & (np.max(abs(v[...,:2]),axis=-1)>v[...,2]) & (mask!=1)
                if label=='open':
                    clean = actual
                    slide_rays = int(side.sum())
                    changed = abs(actual-draw(enabled,2)).max(axis=2)>.001
                    check(not changed[~side].any(),'slide control changed front rays')
                    slide_errors = int(changed.sum())
                if label=='poison':
                    check(np.array_equal(clean,actual),'read absent layer',pose,name)
                if label=='closed':
                    check((actual[valid,2:]<1e-6).all(),'leaked seam')
                if label=='pattern' and enabled==(1,1):
                    changed = abs(actual-draw(enabled,1)).max(axis=2)>.001
                    check(not changed[~side].any(),'face control changed front rays')
                    wrong = int(changed.sum())
                    check((mask==1 and wrong==slide_errors==0) or
                          (mask!=1 and min(wrong,slide_errors)>0),'negative control',pose,name)
                    results[pose+'_'+name] = dict(mask=mask,pattern_side_rays=int(side.sum()),slide_side_rays=slide_rays,
                                                  front_only_differences=wrong,axial_slide_differences=slide_errors)
    return dict(device=ctx['get_string'](0x1F01).decode(),gl=ctx['get_string'](0x1F02).decode(),
                rays_per_draw=h*w,draws=draws,results=results,maximum_error=errors,
                missing_layer_changes=0,closed_light_leaks=0,
                glass_range=glass_range(ctx,stages,packed))


def run():
    SCRATCH.mkdir(parents=True,exist_ok=True)
    os.environ['TMP'] = os.environ['TEMP'] = str(SCRATCH)
    with tempfile.TemporaryDirectory(dir=SCRATCH) as scratch:
        tmp = Path(scratch)
        packed = host(tmp)
        stages = shaders(tmp)
        with patch('sys.argv',['gl_test_context.py']):
            ctx = runpy.run_path(str(REPO/'scripts/perf/gl_test_context.py'))
        try:
            result = gpu(ctx,stages,packed)
        finally:
            ctx['gl'].wglMakeCurrent(None,None)
            ctx['gl'].wglDeleteContext(ctx['context'])
            ctx['user'].ReleaseDC(ctx['window'],ctx['hdc'])
            ctx['user'].DestroyWindow(ctx['window'])
    return dict(spdx='GPL-3.0-or-later',glsl460_sha256=[digest(s.encode()) for s in stages],
                runner_sha256_lf=digest(Path(__file__).read_text(encoding='utf-8').encode()),
                spirv_val='vulkan1.2',pitch=PITCH,interior=SIDE,guard=(PITCH-SIDE)//2,
                channels=['fixed visibility','moving visibility','red direct','green direct'],
                layer_base=dict(aligned=[0,0],rotated=[1,2]),
                absolute_budget=dict(uniform=1e-6,pattern=2e-4),**result,
                scope='Native illuminateAt with light_work::layout and MovingDepth::rows, synthetic '
                      'D32F and R32UI pages and a nearest-filtered RGBA slide. Negative controls '
                      'force only the front shadow face or use face depth for the slide. '
                      'No caster rasterization, viewer, timing or cross-driver claims.')


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--record',action='store_true')
    mode.add_argument('--verify',action='store_true')
    args = parser.parse_args()
    evidence = run()
    if args.record:
        OUT.write_text(json.dumps(evidence,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    if args.verify:
        check(evidence==json.loads(OUT.read_bytes()),'wide projector evidence changed')
    print('PASS projectors',evidence['draws'],'draws',evidence['rays_per_draw'],'rays',evidence['maximum_error'])
