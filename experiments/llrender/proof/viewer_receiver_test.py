# SPDX-License-Identifier: GPL-3.0-or-later
"""Link both complete viewer point utilities and compare selection, contact and visibility."""
import argparse
import ctypes as C
import json
from pathlib import Path
import re

import numpy as np
from replay import require,sha
from room_gpu import B,U,I,P,S,FLOAT,FRAMEBUFFER,COLOUR,SSBO
from viewer_caster_test import context, TEX2D, ARRAY, RGBA, SIDE

HERE = Path(__file__).resolve().parent
VIEW = HERE.parents[2]/'indra/newview'
SHADERS = VIEW/'app_settings/shaders/class1/deferred'
LIVE = SHADERS/'shadowStochasticUtil.glsl'
PRIVATE = HERE/'generated/compositeShadow.frag'
COMMON = SHADERS/'shadowUtil.glsl'
REPORT = HERE.parent/'evidence/viewer-receiver.json'
W,H = 64,32
X,Y = np.meshgrid(np.arange(W),np.arange(H))
PROBES = ((X%8)==0)&((Y%8)==0)
CENTRE = (abs(X+.5-W/2)<4)&(abs(Y+.5-H/2)<4)
UNIT = 4/256
VERTEX = """#version 460 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p*2.-1.,0.,1.);
}
"""
# Synthetic position buffer. The utilities reconstruct their own geometric
# normals. Contact trials project onto a separate four-pixel raised patch.
FRAGMENT = """#version 460 core
uniform vec2 screen_res;
uniform int contact;
vec3 sampleProjectorShadowRGB(vec3 pos,vec3 norm,vec2 pos_screen);
vec4 getPosition(vec2 uv) {
    vec2 pixel=floor(uv*screen_res)+.5-screen_res*.5;
    float dz=contact!=0 && all(lessThan(abs(pixel),vec2(2.))) ? .064 : 0.;
    return vec4(pixel/64.,-4.+dz,1.);
}
layout(location=0) out vec4 result;
void main() {
    vec2 uv=gl_FragCoord.xy/screen_res;
    if (contact!=0 && all(lessThan(abs(gl_FragCoord.xy-screen_res*.5),vec2(4.)))) discard;
    result=vec4(sampleProjectorShadowRGB(getPosition(uv).xyz,vec3(0,0,1),uv),1.);
}
"""


def link(ctx,source):
    fit = (VIEW/'llshadowcascadefit.h').read_text(encoding='utf-8')
    values = dict(re.findall(r'constexpr float (SHADOW_[A-Z_]+) = ([\d.]+)f;',fit))
    defines = '#version 460 core\n'+''.join(f'#define {k} {v}\n' for k,v in values.items())
    shared = defines+'#define SHADOW_COMMON_ONLY\n#define SHADOW_COMMON\n#define SUN_SHADOW\n'
    return ctx['program']([(0x8B31,VERTEX),(0x8B30,shared+COMMON.read_text(encoding='utf-8')),
                           (0x8B30,defines+source.read_text(encoding='utf-8')),(0x8B30,FRAGMENT)])


class Renderer:
    def __init__(self,ctx):
        self.ctx = ctx
        fn = self.fn = ctx['fn']
        self.live,self.private = link(ctx,LIVE),link(ctx,PRIVATE)
        self.loc = fn('glGetUniformLocation',I,U,C.c_char_p)
        self.uniform = fn('glProgramUniform1i',None,U,I,I)
        self.matrix = fn('glProgramUniformMatrix4fv',None,U,I,I,B,P)
        self.draw = fn('glDrawArrays',None,U,I,I)
        self.read = fn('glGetTextureImage',None,U,I,U,U,I,P)
        self.base = fn('glBindTextureUnit',None,U,U)
        self.upload = fn('glTextureSubImage2D',None,U,I,I,I,I,I,U,U,P)
        self.upload3d = fn('glTextureSubImage3D',None,U,I,I,I,I,I,I,I,U,U,P)
        self.clear = fn('glClearBufferfv',None,U,I,P)
        self.reset = fn('glNamedBufferSubData',None,U,S,S,P)
        self.readback = fn('glGetNamedBufferSubData',None,U,S,S,P)
        self.barrier = fn('glMemoryBarrier',None,U)
        self.copy = fn('glCopyImageSubData',None,U,U,I,I,I,I,U,U,I,I,I,I,I,I,I)

        def texture(fmt,width=SIDE,height=SIDE,array=False):
            tex = U()
            fn('glCreateTextures',None,U,I,P)(ARRAY if array else TEX2D,1,C.byref(tex))
            if array:
                fn('glTextureStorage3D',None,U,I,U,I,I,I)(tex,1,fmt,width,height,6)
            else:
                fn('glTextureStorage2D',None,U,I,U,I,I)(tex,1,fmt,width,height)
            for key in (0x2800,0x2801):
                fn('glTextureParameteri',None,U,U,I)(tex,key,0x2601 if array else 0x2600)
            for key in (0x2802,0x2803):
                fn('glTextureParameteri',None,U,U,I)(tex,key,0x812F)
            return tex.value
        self.out = texture(0x8814,W,H)
        self.direct,self.fixed = [(texture(0x8CAC),texture(0x805B)) for _ in range(2)] # D32F, RGBA16
        self.owner,self.source = texture(0x88F0,W,H),texture(0x88F0,W,H) # D24S8
        fn('glTextureParameteri',None,U,U,I)(self.owner,0x90EA,0x1901) # sample stencil
        self.avatars = texture(0x881A,array=True)
        for i,(name,handle) in enumerate(zip(['compositeFixed','compositeTint','compositeOwner','avatarMap_0'],
                                             [*self.fixed,self.owner,self.avatars]),20):
            slot = I()
            fn('glGetUniformiv',None,U,I,P)(self.private,self.loc(self.private,name.encode()),C.byref(slot))
            require(slot.value==i,'wrong texture unit: '+name)
            self.base(i,handle)
        vao,fb,self.diagnostics = U(),U(),U()
        fn('glCreateVertexArrays',None,I,P)(1,C.byref(vao))
        fn('glBindVertexArray',None,U)(vao)
        fn('glCreateBuffers',None,I,P)(1,C.byref(self.diagnostics))
        fn('glNamedBufferStorage',None,U,S,P,U)(self.diagnostics,16,None,0x100)
        fn('glBindBufferBase',None,U,U,U)(SSBO,7,self.diagnostics)
        fn('glCreateFramebuffers',None,I,P)(1,C.byref(fb))
        fn('glNamedFramebufferTexture',None,U,U,U,I)(fb,COLOUR,self.out,0)
        require(fn('glCheckNamedFramebufferStatus',U,U,U)(fb,FRAMEBUFFER)==0x8CD5,'incomplete output')
        fn('glBindFramebuffer',None,U,U)(FRAMEBUFFER,fb)
        fn('glViewport',None,I,I,I,I)(0,0,W,H)
        # Reuse a single physical tile in the two paired atlases. Six separate
        # avatar layers still make incorrect dominant-axis choices observable.
        for program in (self.private,self.live):
            self.uniform(program,self.loc(program,b'proj_shadow_atlas'),0)
            self.uniform(program,self.loc(program,b'proj_shadow_trans_atlas'),1)
            self.params(program,'screen_res',W,H)
            self.params(program,'proj_shadow_tile',0,0,0,1/SIDE)
            self.params(program,'proj_shadow_light_size',.02,.02)
            for face in range(6):
                self.params(program,f'proj_shadow_cells[{face}]',0,0,SIDE,512)
            proj = np.eye(4,dtype='f4')
            proj[3,:] = (0,0,-1,0)
            proj[0,0],proj[1,1] = .25,.5
            self.matrix(program,self.loc(program,b'projection_matrix'),1,1,proj.ctypes.data)
        self.check('link and setup')

    def check(self,label):
        err = self.ctx['gl'].glGetError()
        require(not err,label+' GL '+hex(err))

    def params(self,prog,name,*values):
        loc = self.loc(prog,name.encode())
        require(loc>=0,'missing '+name)
        self.fn('glProgramUniform%df'%len(values),None,U,I,*([C.c_float]*len(values)))(prog,loc,*values)

    def inputs(self,owner,maps,depth,tint):
        packed = np.asarray(0x65432100|owner.astype('u4'),order='C')
        self.upload(self.source,0,0,0,W,H,0x84F9,0x84FA,packed.ctypes.data)
        self.copy(self.source,TEX2D,0,0,0,0,self.owner,TEX2D,0,0,0,0,W,H,1)
        self.upload3d(self.avatars,0,0,0,0,SIDE,SIDE,6,RGBA,0x140B,maps.ctypes.data)
        for i,(d,t) in enumerate((self.direct,self.fixed)):
            z = np.broadcast_to(np.array(depth[i],dtype='f4'),(SIDE,SIDE)).copy()
            rgba = np.broadcast_to(np.array(tint[i],dtype='f4'),(SIDE,SIDE,4)).copy()
            self.upload(d,0,0,0,SIDE,SIDE,0x1902,FLOAT,z.ctypes.data)
            self.upload(t,0,0,0,SIDE,SIDE,RGBA,FLOAT,rgba.ctypes.data)
        self.check('inputs')

    def run(self,variant,offset,rotation,height,contact,trans):
        prog = self.private if variant=='composite' else self.live
        data = np.eye(4,dtype='f4')
        data[:3,:3] = rotation
        data[:3,3] = offset-rotation@np.array([0,0,-4])
        origin = -rotation.T@data[:3,3]
        self.matrix(prog,self.loc(prog,b'proj_shadow_matrix'),1,1,data.ctypes.data)
        self.params(prog,'proj_shadow_origin',*origin)
        self.params(prog,'proj_shadow_grid',-2 if trans else -1,.05,12,0)
        self.uniform(prog,self.loc(prog,b'contact'),int(contact))
        if prog==self.private:
            self.params(prog,'compositeHeight',height)
        d,t = self.fixed if variant=='fixed' else self.direct
        self.base(0,d)
        self.base(1,t)
        self.ctx['use'](prog)
        counts = np.zeros(4,'u4')
        self.reset(self.diagnostics,0,16,counts.ctypes.data)
        self.clear(0x1800,0,(C.c_float*4)())
        self.draw(4,0,3)
        self.barrier(0x2000|0x0200)
        self.readback(self.diagnostics,0,16,counts.ctypes.data)
        rgb = np.empty((H,W,4),'f4')
        self.read(self.out,0,RGBA,FLOAT,rgb.nbytes,rgb.ctypes.data)
        self.check(variant)
        require(np.isfinite(rgb).all() and (rgb[:,:,3]==1-(CENTRE & contact)).all(),'missing pixels')
        return rgb[:,:,:3],counts



def coverage(maps,offset,rotation):
    # Independent double-precision cube ray and 16-tap positive cubic.
    p = np.stack([(X+.5-W/2)*UNIT,(Y+.5-H/2)*UNIT,np.zeros_like(X)],axis=-1)@rotation.T+offset
    x,y,z = p.transpose(2,0,1)
    axis = np.argmax(abs(p[:,:,[2,0,1]]),axis=2)
    face = np.where(axis==0,np.where(z<=0,0,5),np.where(axis==1,1+(x<0),3+(y<0)))
    s = np.where(axis==0,np.where(z<=0,x,-x),np.where(axis==1,np.sign(x)*z,x))
    t = np.where(axis==2,np.sign(y)*z,y)
    uv = 271.5+256*np.stack((s,t),axis=2)/np.max(abs(p),axis=2)[:,:,None]
    ix,iy = np.floor(uv).astype(int).transpose(2,0,1)
    def basis(t):
        return [(1-t)**3/6,(4-6*t*t+3*t**3)/6,(1+3*t+3*t*t-3*t**3)/6,t**3/6]
    field = np.zeros((H,W,3))
    for j,b in enumerate(basis(uv[:,:,1]-iy)):
        for i,a in enumerate(basis(uv[:,:,0]-ix)):
            field += maps[face,iy+j-1,ix+i-1,:3]*(a*b)[:,:,None]
    bad = (field[:,:,1]<=0)|(field[:,:,2]>0)
    shadow = np.clip(field[:,:,0]/np.where(bad,1,field[:,:,1]),0,1)
    u = np.minimum(8*shadow,1)
    return 1-shadow*u*(2-u),bad,face


def suite(r):
    atlas = np.zeros((6,SIDE,SIDE,4),'f2')
    fixed = (1,.5,.25,.5)
    live = (.25,.375,.75,.5)
    cases = {}
    def trial(name,*,offset=(0,0,-4),rotation=np.eye(3),height=4,owner=1,opacity=.5,
              depth=(1,1),tint=(live,fixed),trans=True,contact=None):
        own = np.broadcast_to(np.array(owner,'u1'),(H,W)).copy()
        if contact is not None:
            own[CENTRE] = contact
        atlas.fill(0)
        atlas[...,1] = 1
        if isinstance(opacity,str):
            if opacity=='unknown':
                atlas[...,0] = 1
                atlas[...,2] = .125
            elif opacity=='empty':
                atlas[...,1] = 0
            elif opacity=='mixed':
                atlas[0,:,254:267,2] = .125
                atlas[0,:,286:,0] = .375
                atlas[0,:,286:,1] = .5
            elif opacity=='gradient':
                # Independent variation along both texture axes and between layers.
                v,u = np.ogrid[:SIDE,:SIDE]
                for i,a in enumerate(atlas):
                    a[...,0] = (i+1)/16+(u+2*v)/4096
            else:
                raise ValueError(opacity)
        else:
            atlas[...,0] = opacity
        r.inputs(own,atlas,depth,tint)
        def run(variant):
            return r.run(variant,np.asarray(offset),rotation,height,contact is not None,trans)
        direct,c0 = run('live')
        static,c1 = run('fixed')
        test,counts = run('composite')
        require(not c0.any() and not c1.any(),name+' baseline wrote counters')
        active = ~(CENTRE & (contact is not None))
        selected = active & (own==1) & (height>0) & (abs(offset[2]+height)<=.014) & (rotation[2,2]>.94)
        vis,bad,face = coverage(atlas,np.array(offset),rotation)
        used = selected & ~bad
        category = np.where(used,2+(vis<1),selected.astype('i4'))
        expected = np.bincount(category[PROBES & active & (height>0)],minlength=4)
        require(np.array_equal(counts,expected),f'{name} sparse SSBO {counts} expected {expected}')
        fallback = active & ~used
        require(np.array_equal(test[fallback].view('u4'),direct[fallback].view('u4')),
                name+' changed detailed path')
        if contact is not None:
            # At the first march step dz is between the two smooth plateaux.
            # The original obtains exactly 85% contact occlusion for either owner.
            require(not trans and np.allclose(static[active],.15,atol=2e-6),name+' missing contact')
            if not contact:
                static[active] = 1
        ideal = static * vis[...,None]
        err = np.abs(test[used]-ideal[used]).max(initial=0)
        require(err<.002,name+' composite visibility mismatch '+str(err))
        cases[name] = dict(faces=np.unique(face).tolist(),fallback=int(fallback.sum()),used=int(used.sum()),
                           diagnostic=counts.tolist(),max_abs=float(err),
                           mean_rgb=test[active].astype(float).mean(axis=0).round(7).tolist())
        return test[active]

    # Different colours make accidental cross-atlas tint reads observable.
    result = trial('down')
    require(np.allclose(result,[.5,.25,.125],atol=1.e-5),'wrong static tint product')
    require((trial('fixed_blocked',depth=(1,.45))==0).all(),'lost solid static shadow')
    require((trial('live_blocked',depth=(.45,1),trans=False)==.5).all(),'dynamic shadow applied twice')
    require((trial('tint_behind',tint=(live,(0,0,0,1)))==.5).all(),'tint behind receiver')
    require((trial('avatar_opaque',opacity=1)==0).all(),'lost opaque coverage')
    require((trial('avatar_clear',opacity=0,trans=False)==1).all(),'clear coverage')
    trial('avatar_low_opacity',opacity=.0625)
    trial('unknown',opacity='unknown')
    trial('missing_denominator',opacity='empty')
    trial('zero_height',height=0)
    trial('self',owner=0)
    trial('outside_plane',height=4.016)
    trial('inside_plane',height=4.013)
    # Rotate the view relative to the lamp. The reconstructed eye-space normal
    # now points away from the floor normal in the lamp frame.
    trial('tilted',rotation=np.array([[.8,0,.6],[0,1,0],[-.6,0,.8]]))
    trial('mixed',opacity='mixed',owner=X>=16)
    require(min(cases['mixed']['diagnostic'])>0,'missing mixed dispatch path')
    for axis,offset in [('px',(6,.875,-4)),('nx',(-6,.375,-4)),
                        ('py',(.625,6,-4)),('ny',(-.75,-6,-4)),('tie',(4.0078125,.25,-4))]:
        trial(axis,offset=offset,opacity='gradient')
    edge = (np.arange(SIDE)[None,:]>=SIDE//2).astype('f4')
    trial('penumbra_self',owner=0,depth=(edge,1-edge))
    result = trial('penumbra_mix',owner=Y>=H//2,opacity=.5,depth=(edge,1-edge),trans=False)
    require(((result>0)&(result<.5)).any(),'absent PCF edge')
    trial('static_contact',contact=1,trans=False)
    trial('avatar_contact',contact=0,trans=False)
    trial('self_contact',contact=0,owner=0,trans=False)
    trial('unknown_contact',contact=0,opacity='unknown',trans=False)
    return cases


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    with context() as ctx:
        cases = suite(Renderer(ctx))
        result = dict(gl=ctx['get_string'](0x1F02).decode(),device=ctx['get_string'](0x1F01).decode(),
                      sha256={s.name:sha(s.read_bytes()) for s in (COMMON,LIVE,PRIVATE)},
                      size=[W,H],depth='D32F',tint='RGBA16',owner='detached D24S8 stencil copy',
                      coverage='six RGBA16F layers, 544 x 544',binding=7,
                      sparse_counts=['unselected','uncertain','clear','covered'],
                      total_unchanged_pixels=sum(c['fallback'] for c in cases.values()),
                      total_selected_pixels=sum(c['used'] for c in cases.values()),
                      max_abs=max(c['max_abs'] for c in cases.values()),cases=cases,
                      limits='Offscreen complete shader utilities. Synthetic getPosition, depth, tint, '
                      'owners and resolved maps. One shared physical atlas tile. Counts read synchronously. '
                      'No live viewer geometry, ownership classification, asynchronous ring or performance claim.')
    output = json.dumps(result,indent=2,allow_nan=False)+'\n'
    if args.record:
        REPORT.write_text(output,encoding='utf-8')
    print(output)


if __name__=='__main__':
    main()
