# SPDX-License-Identifier: GPL-3.0-or-later
"""World PBR materials, sampled against pinned Firestorm shaders on a local GL context."""
import argparse
import csv
import ctypes as C
import itertools
import json
import os
from pathlib import Path
import runpy
import subprocess
import tempfile
from unittest.mock import patch

import numpy as np

from inventory import ORACLE, SHADER, TAG
from light_subjects import REPO, SCRATCH
from material_family import (COLOUR, FBO, FLOAT, I, P, RGBA, RGBA32F, TEX, U, digest)
from transmission_test import build
from vectors import check


HERE = Path(__file__).resolve().parent
TARGET = HERE.parent/'evidence/pbr-family.json'
W = H = 16
DEPTH32F, DEPTH, DEPTH_ATTACHMENT = 0x8CAC, 0x1902, 0x8D00
SIZES = dict(position=3, normal=3, tangent=4, texcoord0=2, diffuse_color=4)
NAMES = ('base_color','normal','metallic_roughness','emissive')
EPS = 2**-16
# First event in each pair has the supplied rig.
EVENTS = (89,94,91,155,157)
CASE_NAMES = ('opaque','mask','blend','blend_clip_control','glow','shadow_mask','shadow_blend')
# Pass IDs in pbr_family.slang. Also request the optional mask in the
# forward subject as a synthetic control, separate from the cache entry.
CASES = ((0,-1.),(0,.5),(1,-1.),(1,.5),(2,.5),(3,.5),(4,-1.))


def subjects():
    hashes = {}

    def git(*args):
        return subprocess.check_output(['git', *args], cwd=REPO)

    def read(path):
        data = git('show',ORACLE+':'+path)
        hashes[path] = digest(data)
        return data.decode().replace('\r\n','\n')

    def body(src, signature):
        start = src.index(signature)
        return src[start:src.index('\n}',start)+2]+'\n'

    check(git('rev-parse',TAG+'^{commit}').decode().strip()==ORACLE, 'Firestorm pin')
    manager = read('indra/newview/llviewershadermgr.cpp')
    check('GBUFFER_FLAG_HAS_PBR      0.67' in read('indra/llrender/llshadermgr.cpp'),'PBR flag')
    with (TARGET.parent/'programs.csv').open(encoding='utf-8') as f:
        labels = {int(r['event']):r['label'] for r in csv.DictReader(f)}
    srgb = body(read(SHADER+'class1/environment/srgbF.glsl'),'vec3 srgb_to_linear(')
    normal = body(read(SHADER+'class1/deferred/globalF.glsl'),'vec4 encodeNormal(')
    uv = read(SHADER+'class1/deferred/textureUtilV.glsl')
    stages = {}
    for program,vert,frag,label in (
            (0,'pbropaque','pbropaque','Deferred PBR Opaque Shader'),
            (1,'pbralpha','pbralpha','Deferred PBR Alpha Shader'),
            (2,'pbrglow','pbrglow','PBR Glow Shader'),
            (3,'pbrShadowAlphaMask','pbrShadowAlphaMask','Deferred GLTF Shadow Alpha Mask Shader'),
            (4,'pbrShadowAlphaMask','pbrShadowAlphaBlend','Deferred GLTF Shadow Alpha Blend Shader')):
        check('deferred/'+vert+'V.glsl' in manager and 'deferred/'+frag+'F.glsl' in manager, label)
        vertex = read(SHADER+'class1/deferred/'+vert+'V.glsl')
        fragment = read(SHADER+('class2' if program==1 else 'class1')+'/deferred/'+frag+'F.glsl')
        for i,(name,width) in enumerate(SIZES.items()):
            key = 'emissive' if program==2 and name=='diffuse_color' else name
            decl = f'in vec{width} {key};'
            if key not in ('normal','tangent') or program < 2:
                check(decl in vertex,decl)
            vertex = vertex.replace(decl,f'layout(location={i}) '+decl)
        vertex += '\n'+uv+'\nmat4 getObjectSkinnedTransform(){return mat4(0,1,0,0,-1,0,0,0,0,0,1,0,0,0,.25,1);}\n'
        if program >= 3:
            vertex += '\nvoid passTextureIndex(){}\n'
        if program==0:
            fragment = '#define HAS_EMISSIVE 1\n#define GBUFFER_FLAG_HAS_PBR 0.67\n'+fragment
            fragment += '\nvoid mirrorClip(vec3 pos){}\n'+normal
        if program==1:
            # Preserve the shader's own texture reads, color conversion, tangent
            # reconstruction, cutoff and opacity. Export at the lighting boundary.
            fragment = (fragment[fragment.index('uniform sampler2D diffuseMap'):fragment.index('// Lights')]
                        +'\nlayout(location=0) out vec4 debug_out[4];\nvoid main(){\n'
                        +fragment[fragment.index('vec4 basecolor = texture'):fragment.index('float scol = 1.0;')]
                        +fragment[fragment.index('vec3 orm = texture'):fragment.index('// PBR IBL')]
                        +fragment[fragment.index('float a = basecolor.a'):fragment.index('float final_scale = 1;')]
                        +'\ndebug_out[0]=vec4(col,a);\ndebug_out[1]=vec4(ao,perceptualRoughness,metallic,0);\n'
                        +'debug_out[2]=vec4(norm,0);\ndebug_out[3]=vec4(colorEmissive,0);\n}\n')
            fragment = fragment.replace('out vec4 frag_color;','')
        if program < 3:
            fragment = srgb+fragment
        for unit,name in enumerate(('diffuseMap','bumpMap','specularMap','emissiveMap')):
            decl = 'uniform sampler2D '+name
            fragment = fragment.replace(decl,f'layout(binding={unit}) '+decl)
        for rigged in (False,True):
            event = EVENTS[program]+int(not rigged)
            check(' '.join(labels[event].split())==('Skinned ' if rigged else '')+label,event)
            hdr = '#version 460 core\n'+('#define HAS_SKIN 1\n' if rigged else '')
            stages[program,rigged,False] = hdr+vertex,hdr+fragment
            if program==1:
                stages[program,rigged,True] = hdr+vertex,hdr+'#define HAS_ALPHA_MASK 1\n'+fragment
    return stages,hashes


def sample_maps():
    y,x = np.mgrid[:H,:W]
    maps = np.empty((4,H,W,4),np.float32)
    ramp = np.array([0,.04044,.04045,.04046,.8,.25,.5,1],np.float32)
    maps[0,...,0] = ramp[x%8]
    maps[0,...,1] = (y+1)/H
    maps[0,...,2] = .875
    # Include both FP32 neighbors of each mask operand, and test the
    # 0.05 and 0.88 reference dither boundaries with unit vertex alpha.
    def edge(n):
        v = np.float32(n)
        return (np.nextafter(v,np.float32(0)),v,np.nextafter(v,np.float32(1)))
    maps[0,...,3] = np.array([0,1,.125,.25,*edge(.05),*edge(.5),*edge(.625),*edge(.88)])[x]
    maps[1] = np.stack([.21+x/32,.1+y/16,np.full_like(x,.9,dtype=float),.1+x/32],axis=-1)
    maps[2] = np.stack([x/W,y/H,(x+y)/32,.1+y/10],axis=-1)
    maps[3] = np.stack([ramp[y%8],1-x/W,y/H,x/W],axis=-1)
    return maps


def controls(animated):
    eye = np.eye(4,dtype=np.float32)
    view,proj,anim = eye.copy(),eye.copy(),eye.copy()
    view[2,3] = -3576
    proj[2,2:] = [.5,.25]
    khr = np.zeros((4,2,4),np.float32)
    khr[:,0,:2] = 1
    if animated:
        anim[0],anim[1] = [0,-1,0,1],[1,0,0,0]
        khr[0,1,:2] = [.125,-.25]
        khr[1,0,:3],khr[1,1,:2] = [-.67,.9,.37],[.83,.08]
        khr[2,0,:3],khr[2,1,:2] = [.85,.61,-.58],[.25,.04]
        khr[3,0,:3],khr[3,1,:2] = [.47,-.92,.109],[.15,.88]
    matrices = dict(modelview_matrix=view,projection_matrix=proj,modelview_projection_matrix=proj@view,
                    texture_matrix0=anim,normal_matrix=eye[:3,:3].copy())
    factors = [.625,.75,0,0] if animated else [.375,.875,0,0]
    emissive = [1.5,.25,.75,0] if animated else [.25,2.,.5,0]
    block = np.vstack(([[0,0,0,W],factors,emissive],[[0,-1,0,0],[1,0,0,0],[0,0,1,.25]],
                      view[:3],proj,anim[:2],khr.reshape(8,4))).astype(np.float32)
    return block,matrices,khr


def gpu(ctx, references, candidate):
    fn = ctx['fn']
    vao,fb = U(),U()
    fn('glCreateVertexArrays',None,I,P)(1,C.byref(vao))
    fn('glBindVertexArray',None,U)(vao)
    fn('glCreateFramebuffers',None,I,P)(1,C.byref(fb))
    fn('glBindFramebuffer',None,U,U)(FBO,fb)
    buffers,textures = (U*2)(),(U*9)()
    fn('glCreateBuffers',None,I,P)(2,buffers)
    fn('glCreateTextures',None,U,I,P)(TEX,9,textures)
    for i,tex in enumerate(textures):
        fn('glTextureStorage2D',None,U,I,U,I,I)(tex,1,DEPTH32F if i==8 else RGBA32F,W,H)
        if i<4:
            fn('glBindTextureUnit',None,U,U)(i,tex)
            for key in (0x2800,0x2801):
                fn('glTextureParameteri',None,U,U,I)(tex,key,0x2600)
        else:
            attachment = DEPTH_ATTACHMENT if i==8 else COLOUR+i-4
            fn('glNamedFramebufferTexture',None,U,U,U,I)(fb,attachment,tex,0)
    fn('glDrawBuffers',None,I,P)(4,(U*4)(*range(COLOUR,COLOUR+4)))
    check(fn('glCheckFramebufferStatus',U,U)(FBO)==0x8CD5,'PBR MRT')
    fn('glViewport',None,I,I,I,I)(0,0,W,H)
    fn('glEnable',None,U)(0x0B71)
    fn('glBindBuffer',None,U,U)(0x8892,buffers[0])
    offset = 0
    for i,size in enumerate(SIZES.values()):
        fn('glEnableVertexAttribArray',None,U)(i)
        fn('glVertexAttribPointer',None,U,I,U,C.c_ubyte,I,P)(i,size,FLOAT,0,sum(SIZES.values())*4,offset)
        offset += size*4

    def upload(index, array):
        fn('glNamedBufferData',None,U,C.c_ssize_t,P,U)(buffers[index],array.nbytes,array.ctypes.data,0x88E8)

    def link(pair):
        return ctx['program']([(0x8B31,pair[0]),(0x8B30,pair[1])])

    def draw(program, planes):
        ctx['use'](program)
        fn('glClear',None,U)(0x4000|0x100)
        fn('glDrawArrays',None,U,I,I)(4,0,3)
        out = np.empty((planes,H,W,4),np.float32)
        depth = np.empty((H,W),np.float32)
        for i,plane in enumerate(out):
            fn('glReadBuffer',None,U)(COLOUR+i)
            fn('glReadPixels',None,I,I,I,I,U,U,P)(0,0,W,H,RGBA,FLOAT,plane.ctypes.data)
        fn('glReadPixels',None,I,I,I,I,U,U,P)(0,0,W,H,DEPTH,FLOAT,depth.ctypes.data)
        check(ctx['gl'].glGetError()==0 and np.isfinite(out).all() and np.isfinite(depth).all(),'draw')
        return out,depth

    def original(ref, block, matrices, khr):
        def location(name):
            return fn('glGetUniformLocation',I,U,C.c_char_p)(ref,name.encode())
        for name,value in matrices.items():
            fn(f'glProgramUniformMatrix{len(value)}fv',None,U,I,I,C.c_ubyte,P)(
                ref,location(name),1,1,value.ctypes.data)
        for i,name in enumerate(NAMES):
            slot = location('texture_'+name+'_transform[0]')
            fn('glProgramUniform4fv',None,U,I,I,P)(ref,slot,2,khr[i].ctypes.data)
        for name,n in (('metallicFactor',block[1,1]),('roughnessFactor',block[1,0]),
                       ('minimum_alpha',block[0,2]),('shadow_target_width',W)):
            fn('glProgramUniform1f',None,U,I,C.c_float)(ref,location(name),n)
        fn('glProgramUniform3fv',None,U,I,I,P)(ref,location('emissiveColor'),1,block[2].ctypes.data)

    def upload_map(i,image):
        fn('glTextureSubImage2D',None,U,I,I,I,I,I,U,U,P)(textures[i],0,0,0,W,H,RGBA,FLOAT,image.ctypes.data)

    stages = {key:link(pair) for key,pair in references.items()}
    new = link(candidate)
    maps = sample_maps()
    for i,tex in enumerate(maps):
        upload_map(i,tex)
    fn('glBindBufferBase',None,U,U,U)(0x8A11,4,buffers[1])
    summary = {k:dict(discarded=0,max_abs_error=0.) for k in CASE_NAMES}
    draw_count = 0
    for rigged,animated,back,sign,alpha in itertools.product((False,True),(False,True),(False,True),(-1,1),(.8,1)):
        tri = [(-1,-1),(3,-1),(-1,3)]
        if back:
            tri.reverse()
        vertices = np.array([[x,y,3576.125, 0,0,1, 1,0,0,sign, (x+1)/2,(y+1)/2, .75,.5,.875,alpha]
                             for x,y in tri],np.float32)
        upload(0,vertices)
        block,matrices,khr = controls(animated)
        for name,(mode,cutoff) in zip(CASE_NAMES,CASES,strict=True):
            block[0,:3] = mode,rigged,cutoff
            upload(1,block)
            ref = stages[mode,rigged,mode==1 and cutoff>0]
            original(ref,block,matrices,khr)
            planes = 4 if mode<2 else 1
            expected,z_ref = draw(ref,planes)
            actual,z = draw(new,planes)
            check(np.array_equal(z,z_ref),'coverage or depth mismatch',name,rigged,animated,back,sign,alpha)
            live = z<1
            check(live.any() and np.all(z[live]==(.71875 if rigged else .65625)),'depth',name)
            if not animated and mode!=4:
                threshold = maps[0,...,3]*(np.float32(alpha) if mode in (0,3) else 1)
                mask = threshold>=cutoff
                check(np.array_equal(live,np.rot90(mask,-1) if rigged else mask),'mask',name,rigged,alpha)
            if mode==1:
                check(np.all((actual[2,...,2][live]<0)==back),'oriented normals')
            err = np.abs(expected-actual)
            worst = float(err.max())
            check(worst<=EPS,'sample',name,rigged,animated,back,sign,alpha,worst,
                  np.unravel_index(err.argmax(),err.shape))
            row = summary[name]
            row['max_abs_error'] = max(row['max_abs_error'],worst)
            row['discarded'] += int((~live).sum())
            draw_count += 1
    check(summary['mask']['discarded']==summary['shadow_mask']['discarded']>
          summary['blend_clip_control']['discarded']>0, 'alpha controls')
    # The tagged formula is undefined at n.z = -1. Separately require
    # deterministic, finite packing of a flat normal on a back face.
    maps[1,...,:3] = [.5,.5,1]
    upload_map(1,maps[1])
    block[0,:3] = 0,False,-1
    upload(1,block)
    out,z = draw(new,4)
    check((z<1).all() and (out[2,...,:2]==[1.,.5]).all(),'south pole normal')
    return dict(device=ctx['get_string'](0x1F01).decode(),gl=ctx['get_string'](0x1F02).decode(),
                draws_per_path=draw_count,fragments_per_path=W*H*draw_count,depth_mismatches=0,
                max_abs_error=max(r['max_abs_error'] for r in summary.values()),cases=summary,
                extra_south_pole_pixels=W*H)


def run():
    SCRATCH.mkdir(parents=True,exist_ok=True)
    os.environ['TMP'] = os.environ['TEMP'] = str(SCRATCH)
    reference,hashes = subjects()
    with tempfile.TemporaryDirectory(dir=SCRATCH) as scratch:
        tmp = Path(scratch)
        output = (build(tmp,'pbr_family.slang','pbrVertex',[4],'vert'),
                  build(tmp,'pbr_family.slang','pbrFragment',[0,1,2,3,4],'frag'))
        with patch('sys.argv',['gl_test_context.py']):
            ctx = runpy.run_path(str(REPO/'scripts/perf/gl_test_context.py'))
        try:
            result = gpu(ctx,reference,output)
        finally:
            ctx['gl'].wglMakeCurrent(None,None)
            ctx['gl'].wglDeleteContext(ctx['context'])
            ctx['user'].ReleaseDC(ctx['window'],ctx['hdc'])
            ctx['user'].DestroyWindow(ctx['window'])
    files = [Path(__file__).resolve(),HERE/'pbr_family.slang',HERE.parent/'shaders/pbr_response.slang']
    return dict(spdx='GPL-3.0-or-later',oracle=TAG,commit=ORACLE,oracle_sha256=hashes,
                source_sha256_lf={f.name:digest(f.read_bytes().replace(b'\r\n',b'\n')) for f in files},
                glsl460_sha256=[digest(s.encode()) for s in output],spirv_val='vulkan1.2',
                events=sorted([i+j for i in EVENTS for j in (0,1)]),tangent_signs=[-1,1],
                front_and_back=True,opacity=[.8,1],mapping=['identity','SL animation and four KHR transforms'],
                eye_origin_z=3576,window_depth=[.65625,.71875],absolute_budget=EPS,**result,
                scope='Sampled deferred PBR, glow, prelight class 2 alpha and scalar shadow coverage. '
                      'The optional forward mask is an additional synthetic permutation. The exact negative Z '
                      'pole uses an independent finite control because reference packing is undefined. '
                      'One supplied affine pose, nearest RGBA32F inputs and exact transforms. No joint decoding, '
                      'arbitrary camera tilt, clips, HUD, alpha lighting, colored shadows, VSM, timing or viewer.')


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--record',action='store_true')
    mode.add_argument('--verify',action='store_true')
    args = parser.parse_args()
    evidence = run()
    if args.record:
        TARGET.write_text(json.dumps(evidence,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    if args.verify:
        check(evidence==json.loads(TARGET.read_bytes()),'PBR evidence changed')
    print('PASS PBR',evidence['draws_per_path'],'draws per path, maximum error',evidence['max_abs_error'])
