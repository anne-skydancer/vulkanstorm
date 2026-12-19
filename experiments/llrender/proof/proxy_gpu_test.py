# SPDX-License-Identifier: GPL-3.0-or-later
"""Driver check of the proxy caster, 8-sample packing and four-gather receiver.

python -B proxy_gpu_test.py [--room PATH_TO_M1_ROOM] [--record]
Only anonymous aggregates leave the offline replay.
"""
import argparse
import ctypes as C
import hashlib
import json
import os
from pathlib import Path
import re
import runpy
import tempfile
from unittest.mock import patch

import numpy as np

import transmission_test as tr
from replay import require

SIDE, INTERIOR, N, FAR = 544, 512, .05, 10.
TMP = tr.REPO/'.fixture-tmp/m01'
TARGET = tr.HERE.parent/'evidence/proxy-gpu.json'
U, I, B, P, S = C.c_uint, C.c_int, C.c_ubyte, C.c_void_p, C.c_ssize_t
FB, COLOR, DEPTH, FLOAT, UINT = 0x8D40, 0x8CE0, 0x8D00, 0x1406, 0x1405


def stages(tmp):
    slots = {'proxyCast':[0], 'proxyDepth':[], 'proxyScreen':[],
             'proxyResolve':[0,12], 'proxyCheck':[23]}
    src = {}
    for name,bindings in slots.items():
        stage = 'vert' if name in ('proxyCast','proxyScreen') else 'frag'
        src[name] = tr.build(tmp,'proxy_caster.slang',name,bindings,stage,
            fullscreen=name=='proxyScreen',
            spirv_capability='spvImageGatherExtended' if name=='proxyCheck' else None)
    check = src['proxyCheck']
    fragment = check[check.index('uniform usampler2DArray'):check.index('layout(location = 0)')]
    require(fragment.count('textureGather(')==4 and 'proxyVisibility_0(' in fragment,
            'receiver extraction changed')
    embedded=(tr.HERE/'generated/proxy_caster.inl').read_text(encoding='utf-8')
    raw=dict(re.findall(r'char (\w+)\[\]=R"PROXY\((.*?)\)PROXY";',embedded,re.S))
    for entry in ['Cast','Depth','Screen','Resolve']:
        require(src['proxy'+entry]==raw[entry.lower()],'stale '+entry)
    require(raw['declarations'].startswith(fragment),'stale embedded proxy visibility')
    src['lookup'] = '#version 460\n'+raw['declarations']+"""
layout(std430,binding=1) readonly buffer Probes { vec4 points[]; };
layout(location=0) out float visibility;
void main() {
    uint i=uint(gl_FragCoord.y)*544u+uint(gl_FragCoord.x);
    vec4 p=points[i];
    visibility=proxyLookup(p.xy,int(p.z),p.w);
}
"""
    return src


class Device:
    def __init__(self,src):
        with patch('sys.argv',['gl_test_context.py']):
            ctx = runpy.run_path(str(tr.REPO/'scripts/perf/gl_test_context.py'))
        self.ctx=ctx
        try:
            self.open(src)
        except BaseException:
            self.close()
            raise

    def close(self):
        gl=self.ctx['gl']
        gl.wglMakeCurrent(None,None)
        gl.wglDeleteContext(self.ctx['context'])
        self.ctx['user'].ReleaseDC(self.ctx['window'],self.ctx['hdc'])
        self.ctx['user'].DestroyWindow(self.ctx['window'])

    def check(self,where):
        code=self.ctx['gl'].glGetError()
        require(code==0,f'{where}: GL error {hex(code)}')

    def open(self,src):
        fn=self.ctx['fn']
        def link(v,f):
            return self.ctx['program']([(0x8B31,src[v]),(0x8B30,src[f])])
        self.cast=link('proxyCast','proxyDepth')
        self.resolve=link('proxyScreen','proxyResolve')
        self.lookup=link('proxyScreen','lookup')
        location=fn('glGetUniformLocation',I,U,C.c_char_p)(self.lookup,b'proxyMap_0')
        require(location>=0,'missing map uniform')
        fn('glProgramUniform1i',None,U,I,I)(self.lookup,location,23)
        self.far=fn('glGetUniformLocation',I,U,C.c_char_p)(self.lookup,b'proxyFar')
        self.bounds=fn('glGetUniformLocation',I,U,C.c_char_p)(self.lookup,b'proxyBounds[0]')
        require(self.far>=0 and self.bounds>=0,'missing embedded wrapper uniforms')
        self.use=self.ctx['use']
        self.attach=fn('glNamedFramebufferTextureLayer',None,U,U,U,I,I)
        self.status=fn('glCheckNamedFramebufferStatus',U,U,U)
        self.bind=fn('glBindFramebuffer',None,U,U)
        self.enable=fn('glEnable',None,U)
        self.disable=fn('glDisable',None,U)
        self.texture=fn('glBindTextureUnit',None,U,U)
        self.upload=fn('glNamedBufferData',None,U,S,P,U)
        self.clear=fn('glClearBufferfv',None,U,I,P)
        self.draw=fn('glDrawArrays',None,U,I,I)
        self.elements=fn('glDrawElements',None,U,I,U,P)
        self.read=fn('glReadPixels',None,I,I,I,I,U,U,P)
        self.buffers=(U*4)()
        fn('glCreateBuffers',None,I,P)(4,self.buffers)
        base=fn('glBindBufferBase',None,U,U,U)
        base(0x8A11,0,self.buffers[2])
        base(0x90D2,1,self.buffers[3])
        vao=U()
        fn('glCreateVertexArrays',None,I,P)(1,C.byref(vao))
        fn('glBindVertexArray',None,U)(vao)
        fn('glVertexArrayElementBuffer',None,U,U)(vao,self.buffers[1])
        fn('glVertexArrayVertexBuffer',None,U,U,U,S,I)(vao,0,self.buffers[0],0,12)
        fn('glVertexArrayAttribFormat',None,U,U,I,U,B,U)(vao,0,3,FLOAT,0,0)
        fn('glEnableVertexArrayAttrib',None,U,U)(vao,0)
        self.ms,self.map,self.result=U(),U(),U()
        for target,texture in [(0x9102,self.ms),(0x8C1A,self.map),(0x0DE1,self.result)]:
            fn('glCreateTextures',None,U,I,P)(target,1,C.byref(texture))
        fn('glTextureStorage3DMultisample',None,U,I,U,I,I,I,B)(self.ms,8,0x8CAC,SIDE,SIDE,1,1)
        fn('glTextureStorage3D',None,U,I,U,I,I,I)(self.map,1,0x8236,SIDE,SIDE,6)
        fn('glTextureStorage2D',None,U,I,U,I,I)(self.result,1,0x822E,SIDE,SIDE)
        for key in (0x2800,0x2801):
            fn('glTextureParameteri',None,U,U,I)(self.map,key,0x2600)
        self.fb=(U*3)()
        fn('glCreateFramebuffers',None,I,P)(3,self.fb)
        self.attach(self.fb[0],DEPTH,self.ms,0,0)
        fn('glNamedFramebufferReadBuffer',None,U,U)(self.fb[0],0)
        fn('glNamedFramebufferDrawBuffer',None,U,U)(self.fb[0],0)
        fn('glNamedFramebufferTexture',None,U,U,U,I)(self.fb[2],COLOR,self.result,0)
        require(all(self.status(self.fb[i],FB)==0x8CD5 for i in [0,2]),'incomplete FBO')
        self.bind(FB,self.fb[0])
        fn('glClipControl',None,U,U)(0x8CA1,0x935E)  # lower-left, -1..1
        fn('glDepthFunc',None,U)(0x0201)  # LESS
        fn('glViewport',None,I,I,I,I)(0,0,SIDE,SIDE)
        self.enable(0x809D)
        count=I()
        fn('glGetIntegerv',None,U,P)(0x80A9,C.byref(count))
        require(count.value==8,'depth attachment does not have eight samples')
        self.locations=np.empty((8,2),'f4')
        for j,xy in enumerate(self.locations):
            fn('glGetMultisamplefv',None,U,U,P)(0x8E50,j,xy.ctypes.data)
        require(len(np.unique(self.locations,axis=0))==8,'duplicate sample location')
        self.check('setup')

    def put(self,slot,array):
        array=np.ascontiguousarray(array)
        self.upload(self.buffers[slot],array.nbytes,array.ctypes.data,0x88E0)

    def raster(self,vertices,triangles,face=0,origin=(0,0,0)):
        # Camera faces +Z. Proxy geometry is already in agent coordinates.
        scale=INTERIOR/SIDE
        self.put(0,np.asarray(vertices,'f4'))
        self.put(1,np.asarray(triangles,'u4'))
        self.put(2,np.array([[*origin,N],[1,0,0,scale],[0,1,0,scale],[0,0,1,FAR]],'f4'))
        self.bind(FB,self.fb[0])
        self.texture(12,0)
        self.enable(0x0B71)
        self.clear(0x1801,0,C.byref(C.c_float(1)))
        self.use(self.cast)
        self.elements(4,int(np.size(triangles)),UINT,None)
        self.check('caster')
        self.disable(0x0B71)
        self.texture(23,0)
        self.attach(self.fb[1],COLOR,self.map,0,face)
        require(self.status(self.fb[1],FB)==0x8CD5,'resolve FBO')
        self.bind(FB,self.fb[1])
        self.texture(12,self.ms)
        self.use(self.resolve)
        self.draw(4,0,3)
        out=np.empty((SIDE,SIDE),'u4')
        self.read(0,0,SIDE,SIDE,0x8D94,UINT,out.ctypes.data)
        self.check('resolve')
        return out

    def query(self,points,bounds=(0,0,SIDE,SIDE),far=FAR):
        require(0<len(points)<=SIDE*SIDE,'too many queries')
        full=np.empty((SIDE*SIDE,4),'f4')
        full[:]=points[0]
        full[:len(points)]=points
        self.put(3,full)
        self.bind(FB,self.fb[2])
        self.texture(23,self.map)
        self.use(self.lookup)
        extent=np.tile(np.array(bounds,'i4'),(6,1))
        self.ctx['fn']('glUniform4iv',None,I,I,P)(self.bounds,6,extent.ctypes.data)
        self.ctx['fn']('glUniform1f',None,I,C.c_float)(self.far,far)
        self.draw(4,0,3)
        out=np.empty(SIDE*SIDE,'f4')
        self.read(0,0,SIDE,SIDE,0x1903,FLOAT,out.ctypes.data)
        self.check('receiver')
        return out[:len(points)]


def reference(words,points):
    """Scalar cubic basis in texel units. No gathers, swizzles or bilinear sampling."""
    px,py,layer,z=np.asarray(points,'f4').T.astype(float)
    out=np.zeros(len(z))
    def basis(t):
        d=np.abs(t)
        return np.where(d<1,(4-6*d*d+3*d**3)/6,(2-d)**3/6)
    for dy in (-1,0,1,2):
        y=np.floor(py).astype(int)+dy
        for dx in (-1,0,1,2):
            x=np.floor(px).astype(int)+dx
            code=words[layer.astype(int),y,x]
            weight=basis(x-px)*basis(y-py)
            for k in range(2):
                distance=((code>>(12*k))&4095)*FAR/4095
                votes=(code>>(24+4*k))&15
                t=np.clip((z-distance-max(.012,FAR/4095))/.035,0,1)
                out+=weight*(votes.astype(float)/8)*t*t*(3-2*t)
    return 1-out*(1-np.maximum(0,1-8*out)**2)


def compare(g,words,points):
    ref=reference(words,points)
    result=g.query(points)
    delta=np.abs(ref-result)
    require(float(delta.max())<4.e-5,f'visibility error {delta.max()} at {points[delta.argmax()]}')
    return result,float(delta.max())


def synthetic(g):
    # Exact per-sample cuts, independent of hardware ordering. Every sample
    # can be selected in isolation even on a pattern with repeated X or Y.
    vertices,triangles=[],[]
    def rect(x0,y0,x1,y1,d):
        first=len(vertices)
        for x,y in [(x0,y0),(x1,y0),(x1,y1),(x0,y1)]:
            vertices.append([(x-SIDE/2)*d/(INTERIOR/2),(y-SIDE/2)*d/(INTERIOR/2),d])
        triangles.extend([(first,first+1,first+2),(first,first+2,first+3)])
    words=np.zeros((6,SIDE,SIDE),'u4')
    probes=[]
    def word(votes,other=0):
        return ((819 if votes else 0) | (2457<<12 if other else 0) |
                (votes<<24) | (other<<28))
    positions=g.locations.astype(float)
    spacing=min(np.max(abs(a-b)) for j,a in enumerate(positions) for b in positions[j+1:])
    radius=min(spacing*.3,.03)
    require(radius>.008,'unsupported sample spacing')
    for votes in range(9):
        x=32+votes*8
        for y in (40,60):
            for sx,sy in positions[:votes]:
                rect(x+sx-radius,y+sy-radius,x+sx+radius,y+sy+radius,2.)
            if y==60:
                # Farther torso drawn last must never obscure a nearer arm.
                rect(x,y,x+1,y+1,6.)
            words[0,y,x]=word(votes,8-votes if y==60 else 0) if votes or y==40 else (2457|8<<24)
            probes.extend((x+.1,y+.3,0,z) for z in [1.5,2.,2.01,2.03,4.,6.,6.03,8.])
    # One impulse for each individual tap in the 4x4 filter. Unequal phases
    # distinguish left/right, top/bottom and transposed neighbourhoods.
    impulse_start=len(probes)
    for k in range(16):
        x=130+8*k
        i,j=x+k%4-1,120+k//4-1
        rect(i,j,i+1,j+1,2.)
        words[0,j,i]=word(8)
        probes.append((x+.417,120.546,0,8.))
    # Four corners where a receiver inside the last half texel must sample
    # the projection's guard. Poisoning any wrong array layer is tested below.
    for x in (15,528):
        for y in (15,528):
            rect(x,y,x+1,y+1,2.)
            words[0,y,x]=word(8)
            probes.append((15.5 if x==15 else 527.5,15.5 if y==15 else 527.5,0,8.))
    rect(200,200,232,232,2.)
    words[0,200:232,200:232]=word(8)
    rect(200,200,232,232,.02)
    rect(250,250,282,282,11.)
    probes.extend((215.22,218.45,0,z) for z in (1.,2.,2.01,2.03,2.05,9.))
    got=g.raster(vertices,triangles)
    bad=np.argwhere(got!=words[0])
    if len(bad):
        y,x=bad[0]
        raise ValueError(f'{len(bad)} wrong packed texels, first ({x},{y}) {got[y,x]:08x} != {words[0,y,x]:08x}')
    values,err=compare(g,words,np.array(probes,'f4'))
    require(np.all(values[impulse_start:impulse_start+20]<1.),'missing impulse or guard')
    require(np.all(values[-6:-3]==1.) and 0<values[-3]<1 and np.all(values[-2:]<1.e-6),
            'wrong front, self, transition or behind comparison')
    edges=[(x,y,0,9.) for x,y in [(205,205),(204.9,205),(205,204.9),(220,205),(205,220)]]
    clipped=g.query(edges,(205,205,220,220))
    require(clipped[0]<1.e-6 and np.all(clipped[1:]==1.) and
            np.all(g.query(edges,(0,0,0,0))==1.) and np.all(g.query(edges,far=0.)==1.),
            'stale out-of-bounds or disabled lookup')
    # Reuse the same depth texture. An old occluder must leave no ghost.
    empty=g.raster(vertices[-4:],[(0,1,2),(0,2,3)])
    require(not empty.any(),'scratch or layer failed to clear')
    return dict(packed_texels=int(got.size),mismatches=len(bad),votes_tested=list(range(9)),
                two_depth_splits=7,isolated_taps=16,guard_corners=4,disappearance=True,
                disabled_and_half_open_bounds=True,
                receiver_count=len(probes),max_abs_error=err,front_self_transition_behind=values[-6:].tolist())


def rays(vertices,triangles,locations):
    """Perspective-correct double-precision triangle tests at all physical sample locations.

    The extra central ray determines the actual visible self receiver in a
    front view from the lamp. The camera and lamp occupy the same position.
    """
    xy=SIDE/2+INTERIOR/2*vertices[:,:2]/vertices[:,2,None]
    require(np.all(vertices[:,2]>N) and np.all(vertices[:,2]<FAR) and
            xy.min()>3 and xy.max()<SIDE-3,'pose clipped')
    targets=np.full((SIDE,SIDE,9),np.inf)
    offsets=np.vstack([locations,[.5,.5]])
    for tri in triangles:
        p=xy[tri]
        a,b,c=p
        ab=b-a
        ac=c-a
        area=ab[0]*ac[1]-ab[1]*ac[0]
        if abs(area)<1.e-10:
            continue
        x0,y0=np.floor(p.min(0)).astype(int)
        x1,y1=np.ceil(p.max(0)).astype(int)
        x=np.arange(x0,x1)[None,:,None]+offsets[:,0]-a[0]
        y=np.arange(y0,y1)[:,None,None]+offsets[:,1]-a[1]
        u=(x*ac[1]-y*ac[0])/area
        v=(y*ab[0]-x*ab[1])/area
        w=1-u-v
        valid=(u>=0)&(v>=0)&(w>=0)
        z=vertices[tri,2]
        block=targets[y0:y1,x0:x1]
        distance=np.divide(1.,w/z[0]+u/z[1]+v/z[2],out=np.full_like(w,np.inf),where=valid)
        np.minimum(block,distance,out=block)
    return targets


def physical(depth,x,y,z):
    # B-spline at texel centres. Compare every ray independently, before
    # averaging. This measures the loss due to grouping 8 depths into 2.
    total=np.zeros(len(z))
    for dx in [-1,0,1]:
        for dy in [-1,0,1]:
            t=np.clip((z[:,None]-depth[y+dy,x+dx,:8]-.012)/.035,0,1)
            total+=np.mean(t*t*(3-2*t),axis=1)*(4 if dx==0 else 1)*(4 if dy==0 else 1)/36.
    return 1-total*(1-np.maximum(0,1-8*total)**2)


def poses(g,room):
    from coverage_person import person
    from schedule_triangles import assignments
    words=np.zeros((6,SIDE,SIDE),'u4')
    summary=[]
    queries=[]
    for face,(tick,key,box,_) in enumerate(assignments(room)):
        centre=(np.array(box[:3])+box[3:])*.5
        v,tri,_=person(room,tick,key,centre)
        require(len(v)==1910 and len(tri)==3720,'body proxy changed')
        # Alternate lamp sides, including full back views. Include large
        # translations without retaining the actual recorded coordinates.
        origin=np.array([50,3576,40],'f4')
        sign=1 if face%2 else -1
        agent=v[:,[1,2,0]]*np.array([sign,1,sign],'f4')
        agent+=np.array([0,0,2.4],'f4')
        agent+=origin
        words[face]=g.raster(agent,tri,face,origin)
        depth=rays(agent.astype(float)-origin,tri,g.locations)
        votes=np.isfinite(depth[:,:,:8]).sum(axis=2)
        actual=(((words[face]>>24)&15)+(words[face]>>28)).astype(int)
        diff=int(np.abs(votes-actual).sum())
        require(np.all(actual<=8) and votes.sum()>1000 and diff<.003*votes.sum(),
                'sample agreement failed')
        y,x=np.nonzero(np.isfinite(depth[:,:,8]))
        z=depth[y,x,8]
        row=dict(layer=face,visible_body_pixels=len(y),cpu_covered_samples=int(votes.sum()),
                 absolute_vote_count_error=diff)
        summary.append(row)
        for kind,receiver in [('self',z),('other_behind',np.full(len(z),8.)),
                              ('other_in_front',np.ones(len(z)))]:
            queries.append((row,kind,np.column_stack([x,y,np.full(len(x),face),receiver]).astype('f4'),
                            physical(depth,x,y,receiver)))
    require(len(summary)==6,'expected six complete poses')
    for row,kind,pts,truth in queries:
        gpu,error=compare(g,words,pts)
        delta=np.abs(gpu-truth)
        if kind=='other_in_front':
            require(np.all(gpu==1.),'caster behind a receiver cast a shadow')
        require(float(delta.mean())<.005,kind+' mean visible-sample error')
        row[kind]=dict(max_packed_reference_error=error,mean_ray_error=float(delta.mean()),
                       max_ray_error=float(delta.max()),ray_error_over_005=int((delta>.05).sum()))
    return dict(scope='Six recorded full body poses. Lamp-facing self surfaces and other receivers at '
                '1 and 8 metres. No accessories or material alpha. No identity test in proxyLookup.',
                height_translation_m=3576,rows=summary)


def run(room):
    TMP.mkdir(parents=True,exist_ok=True)
    with patch.dict(os.environ,TEMP=str(TMP),TMP=str(TMP)), tempfile.TemporaryDirectory(dir=TMP) as temp:
        src=stages(Path(temp))
        g=Device(src)
        try:
            report=dict(device=g.ctx['get_string'](0x1F01).decode(),gl=g.ctx['get_string'](0x1F02).decode(),
                        glsl_sha256={k:hashlib.sha256(v.encode()).hexdigest() for k,v in src.items()},
                        sample_positions=g.locations.tolist(),width=SIDE,guard=(SIDE-INTERIOR)//2,
                        depth='D32F 8x GL_LESS -1..1',resolve='R32UI 12+12 depth, 4+4 votes',
                        synthetic=synthetic(g))
            if room:
                report['poses']=poses(g,room)
            return report
        finally:
            g.close()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--room',type=Path)
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    result=run(args.room)
    text=json.dumps(result,indent=2,allow_nan=False)+'\n'
    if args.record:
        TARGET.write_text(text,encoding='utf-8')
    print(text)
