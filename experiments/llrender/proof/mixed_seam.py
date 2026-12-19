# SPDX-License-Identifier: GPL-3.0-or-later
"""Native seam and guarded filter differential for the M4 mixed light receiver."""
import argparse
import ctypes as C
import itertools
import json
import os
from pathlib import Path
import runpy
import tempfile
from unittest.mock import patch

import numpy as np

from light_subjects import REPO, SCRATCH
from material_family import COLOUR, FBO, FLOAT, I, P, RGBA, RGBA32F, TEX, U, digest
from transmission_test import build
from vectors import check


HERE = Path(__file__).resolve().parent
SHADERS = HERE.parent/'shaders'
OUT = HERE.parent/'evidence/mixed-seam.json'
PITCH, SIDE = 544, 512
NEAR, FAR, RADIUS = .05, 16., 20.
ARRAY, D32F, DEPTH, R32UI, UINT, RED_INT = 0x8C1A, 0x8CAC, 0x1902, 0x8236, 0x1405, 0x8D94
# World-space axes for -Z, +X, -X, +Y, -Y and +Z in light order.
FRONTS = np.array([[0,0,-1],[1,0,0],[-1,0,0],[0,1,0],[0,-1,0],[0,0,1]],np.float32)
RIGHTS = np.array([[1,0,0],[0,0,1],[0,0,-1],[1,0,0],[1,0,0],[-1,0,0]],np.float32)
UPS = np.array([[0,1,0],[0,1,0],[0,1,0],[0,0,1],[0,0,-1],[0,1,0]],np.float32)
# Use the real illumination routine. Expose both coverage terms and a
# white Lambertian channel to distinguish a leak from a metadata error.
ENTRY = """
[shader("fragment")]
float4 seamFragment(float4 clip:SV_Position):SV_Target {
    float3 p=baseMap.Load(int3(int2(clip.xy),0)).xyz;
    Sampled s;
    s.base=float4(1,1,1,0);
    s.spec=0;
    s.frame=float4(0,0,0,.34);
    s.normal=normalize(-p);
    s.emission=0;
    s.opacity=1;
    float2 coverage;
    float3 light=illuminate(view.lamps[0],fixedA,movingA,p,s.normal,s,coverage);
    return float4(coverage,light.r,1);
}
"""


def shaders(tmp):
    hashes = {}
    for name in ('mixed_world','local_response','cubic_filter','pbr_response','material_response'):
        text = (SHADERS/(name+'.slang')).read_text(encoding='utf-8')
        hashes[name] = digest(text.encode())
        if name=='mixed_world':
            source = text+ENTRY
        else:
            (tmp/(name+'.slang')).write_text(text,encoding='utf-8')
    path = tmp/'receiver.slang'
    path.write_text(source,encoding='utf-8')
    vertex = build(tmp,path,'screenVertex',[],'vert',fullscreen=True)
    def resolve():
        return build(tmp,path,'seamFragment',[0,4,6,7,8,9],'frag',spirv_capability='spvImageGatherExtended')
    fragment = resolve()
    # Negative control in the scratch source only. The guard texels are
    # already sufficient. Re-testing the rounded aperture can lose a tie.
    gate = '(!spot || all(abs(q.xy)<=z*light.cone.xy))'
    check(source.count(gate)==1,'aperture control needs review')
    old = source.replace(gate,'all(abs(projected)<=512.0/544.0)')
    path.write_text(old,encoding='utf-8')
    negative = resolve()
    return (vertex,fragment,negative),hashes


def rays():
    # Select both round-up and safe depths for a mathematically exact
    # tie. Hardware division may use a different rounding path.
    scan = np.linspace(1.,8.,65537,dtype=np.float32)
    aperture = np.float32(SIDE/PITCH)
    up = scan*aperture/scan > aperture
    def select(mask):
        pool = scan[mask]
        return pool[np.linspace(0,len(pool)-1,32,dtype=int)]
    z = np.concatenate([select(up),select(~up)])
    rows = []
    kinds = []
    def add(ray,kind):
        rows.append(ray)
        kinds.append(kind)
    for axis in FRONTS:
        add(z[:,None]*axis,'axis')
    for count in (2,3):
        for axes in itertools.combinations(range(3),count):
            for signs in itertools.product((-1,1),repeat=count):
                ray = np.zeros((len(z),3),np.float32)
                for k,sign in zip(axes,signs):
                    ray[:,k] = sign*z
                add(ray,'edge' if count==2 else 'corner')
                for k in axes:
                    # Move to either side by one ULP, and by a fraction
                    # of one shadow texel at the apparent face boundary.
                    for distance in (np.nextafter(z,np.float32(np.inf)),z*np.float32(1.002)):
                        near = ray.copy()
                        near[:,k] = np.sign(near[:,k])*distance
                        add(near,'adjacent')
    return np.array(rows),np.array(kinds),int(up.sum()),len(scan)


def expected(rays,depth,words,enabled):
    # Choose the greatest signed dot product in Z, X, Y precedence.
    priority = np.array([0,5,1,2,3,4])
    v = rays.astype(np.float64)
    face = priority[np.argmax(v@FRONTS[priority].T,axis=-1)]
    z = np.sum(v*FRONTS[face],axis=-1)
    def coord(axes):
        pos = (PITCH-1)/2+SIDE/2*np.sum(v*axes[face],axis=-1)/z
        base = np.floor(pos).astype(int)
        t = pos-base
        linear = [1-t,t]
        # Uniform cubic B-spline at the four neighboring centres.
        cubic = [(1-t)**3/6,(4-6*t*t+3*t**3)/6,(1+3*t+3*t*t-3*t**3)/6,t**3/6]
        return base,linear,cubic
    x,lx,cx = coord(RIGHTS)
    y,ly,cy = coord(UPS)
    solid = np.zeros_like(z)
    moving = np.zeros_like(z)
    for i,j in itertools.product(range(2),repeat=2):
        # The synthetic D32F card is at 0.25 m, safely in front of
        # every receiver even at the receiver-plane correction limit.
        solid += lx[i]*ly[j]*(depth[face,y+j,x+i]==1)
    for i,j in itertools.product(range(4),repeat=2):
        # Only the near cluster at 0.5 m casts. The second cluster at
        # 12 m is always behind the receiver and must remain uncounted.
        votes = (words[face,y+j-1,x+i-1]>>24)&15
        moving += cx[i]*cy[j]*votes/8
    t = np.minimum(1,moving*8)
    motion = 1-moving*t*(2-t)
    if not enabled[0]:
        solid.fill(1)
    if not enabled[1]:
        motion.fill(1)
    energy = 2*np.square(1-np.linalg.norm(v,axis=-1)/RADIUS)
    return np.stack((solid,motion,energy*solid*motion),axis=-1)


def gpu(ctx,stages):
    fn = ctx['fn']
    rays_in,kinds,up,scanned = rays()
    h,w,_ = rays_in.shape
    points = np.ones((h,w,4),np.float32)
    points[...,:3] = rays_in
    prog,negative = [ctx['program']([(0x8B31,stages[0]),(0x8B30,frag)]) for frag in stages[1:]]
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
    for i,image in enumerate(tex):
        fn('glTextureStorage2D',None,U,I,U,I,I)(image,1,RGBA32F,w,h)
        if i<2:
            data = points if i==0 else np.ones_like(points)
            fn('glTextureSubImage2D',None,U,I,I,I,I,I,U,U,P)(image,0,0,0,w,h,RGBA,FLOAT,data.ctypes.data)
    for image,fmt in zip(arr,(D32F,R32UI)):
        fn('glTextureStorage3D',None,U,I,U,I,I,I)(image,1,fmt,PITCH,PITCH,6)
    for slot,image in ((0,tex[0]),(6,tex[1]),(8,tex[1]),(4,arr[0]),(9,arr[1])):
        for key in (0x2800,0x2801):
            fn('glTextureParameteri',None,U,U,I)(image,key,0x2600)
        fn('glBindTextureUnit',None,U,U)(slot,image)
    fn('glNamedFramebufferTexture',None,U,U,U,I)(fb,COLOUR,tex[2],0)
    check(fn('glCheckFramebufferStatus',U,U)(FBO)==0x8CD5,'FBO')
    fn('glViewport',None,I,I,I,I)(0,0,w,h)
    params = np.zeros((9+27*2,4),np.float32)
    for i in range(6):
        params[9+i*4:13+i*4] = [[0,0,0,NEAR],[*RIGHTS[i],SIDE/PITCH],
                                 [*UPS[i],SIDE/PITCH],[*FRONTS[i],FAR]]
    params[33,3] = RADIUS
    params[34,:3] = 1
    def draw(program,enabled):
        params[2,2:] = enabled
        fn('glNamedBufferData',None,U,C.c_ssize_t,P,U)(ubo,params.nbytes,params.ctypes.data,0x88E8)
        ctx['use'](program)
        fn('glClear',None,U)(0x4000)
        fn('glDrawArrays',None,U,I,I)(4,0,3)
        out = np.empty_like(points)
        fn('glReadPixels',None,I,I,I,I,U,U,P)(0,0,w,h,RGBA,FLOAT,out.ctypes.data)
        check(ctx['gl'].glGetError()==0 and np.isfinite(out).all() and (out[...,3]==1).all(),'draw')
        return out[...,:3]

    depth = np.empty((6,PITCH,PITCH),np.float32)
    votes = np.empty_like(depth,dtype=np.uint32)
    z = FAR*(1-NEAR/.25)/(FAR-NEAR)
    errors = {}
    for label in ('open','occluded','asymmetric'):
        depth.fill(1 if label=='open' else z)
        votes.fill(0 if label=='open' else 8)
        if label=='asymmetric':
            # Exercise address orientation, the guard, bilinear depth,
            # comparison before cubic filtering and the softened onset.
            f,y,x = np.ogrid[:6,:PITCH,:PITCH]
            depth[:] = np.where((2*x+3*y+f)%7<3,1,z)
            votes[:] = (x+y*5+2*f)%9
            votes[(x+2*y+f)%5!=0] = 0
        words = ((votes<<24)|((8-votes)<<28)|round(4095*.5/FAR)|(round(4095*12/FAR)<<12))
        if label=='open':
            words.fill(0)
        upload = fn('glTextureSubImage3D',None,U,I,I,I,I,I,I,I,U,U,P)
        upload(arr[0],0,0,0,0,PITCH,PITCH,6,DEPTH,FLOAT,depth.ctypes.data)
        upload(arr[1],0,0,0,0,PITCH,PITCH,6,RED_INT,UINT,words.ctypes.data)
        switches = [(1,1)] if label=='open' else [(1,1),(1,0),(0,1),(0,0)]
        for enabled in switches:
            actual = draw(prog,enabled)
            truth = expected(rays_in,depth,words,enabled)
            error = np.max(abs(actual-truth),axis=(0,1))
            budget = 2.e-4 if label=='asymmetric' else 1.e-6
            check(error.max()<=budget,label,enabled,'visibility or energy',error)
            errors[label+'_%d_%d'%enabled] = error.tolist()
            if label=='occluded' and enabled==(1,1):
                check((actual[:,:,2]<1.e-6).all(),'unshadowed rays')
                old = draw(negative,enabled)
                leaked = ((old[...,:2]>.99).all(axis=2) & (old[...,2]>.01))
                counts = {k:int(leaked[kinds==k].sum()) for k in ('axis','edge','corner','adjacent')}
                check(counts['axis']==0 and counts['edge'] and counts['corner'],'negative gate ineffective',counts)
    return dict(device=ctx['get_string'](0x1F01).decode(),gl=ctx['get_string'](0x1F02).decode(),
                rays_per_draw=h*w,samples={k:int((kinds==k).sum()*w) for k in counts},
                depth_candidates=scanned,host_round_up=up,depths_per_direction=w,
                negative_rounded_aperture_leaks=counts,corrected_leaks=0,
                max_abs_per_case=errors,max_abs_error=float(np.max(list(errors.values()))))


def run():
    SCRATCH.mkdir(parents=True,exist_ok=True)
    os.environ['TMP'] = os.environ['TEMP'] = str(SCRATCH)
    with tempfile.TemporaryDirectory(dir=SCRATCH) as scratch:
        stages,hashes = shaders(Path(scratch))
        with patch('sys.argv',['gl_test_context.py']):
            ctx = runpy.run_path(str(REPO/'scripts/perf/gl_test_context.py'))
        try:
            result = gpu(ctx,stages)
        finally:
            ctx['gl'].wglMakeCurrent(None,None)
            ctx['gl'].wglDeleteContext(ctx['context'])
            ctx['user'].ReleaseDC(ctx['window'],ctx['hdc'])
            ctx['user'].DestroyWindow(ctx['window'])
    return dict(spdx='GPL-3.0-or-later',source_sha256_lf=hashes,
                runner_sha256_lf=digest(Path(__file__).read_text(encoding='utf-8').encode()),
                glsl460_sha256=[digest(s.encode()) for s in stages],spirv_val='vulkan1.2',
                pitch=PITCH,interior=SIDE,guard=(PITCH-SIDE)//2,near=NEAR,far=FAR,
                channels=['fixed visibility','moving visibility','linear legacy direct illumination'],
                absolute_budget=dict(uniform=1.e-6,asymmetric=2.e-4),**result,
                scope='Point-light receiver with synthetic D32F and packed two-cluster R32UI inputs. '
                      'The negative control restores only the extra rounded aperture test. '
                      'No caster rasterization, projector, scene, timing, viewer or cross-driver claims.')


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
        check(evidence==json.loads(OUT.read_bytes()),'mixed seam evidence changed')
    print('PASS seam',evidence['rays_per_draw'],'rays, negative leaks',evidence['negative_rounded_aperture_leaks'],
          'corrected',evidence['corrected_leaks'],'maximum error',evidence['max_abs_error'])
