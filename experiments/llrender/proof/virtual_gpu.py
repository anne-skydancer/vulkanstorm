# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise sparse local shadow backing on Windows with raster draws and image copies."""
import argparse
import ctypes as C
import json
from math import floor
from pathlib import Path
import runpy
from unittest.mock import patch

import numpy as np

from replay import require, sha

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
TARGET = HERE.parent/'evidence/virtual-gpu.json'
FILTER = REPO/'indra/newview/app_settings/shaders/class1/deferred/shadowStochasticUtil.glsl'
GUARD, INTERIOR = 16, 512
TILE = INTERIOR + 2*GUARD
BLOCK = TILE*4
U, I, P, F, B = C.c_uint, C.c_int, C.c_void_p, C.c_float, C.c_ubyte
TEX, FBO, DEPTH, COLOR = 0x0DE1, 0x8D40, 0x8D00, 0x8CE0
D32F, RGBA16 = 0x8CAC, 0x805B
SPARSE, PAGE_INDEX, PAGE_COUNT, LEVELS = 0x91A6, 0x91A7, 0x91A8, 0x91AA
SCISSOR, ZTEST = 0x0C11, 0x0B71
VERT = """#version 460 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(2.*p-1.,-.25,1.); // 0.375 window depth
}
"""
# The viewer's CPU sets the physical and interior sizes independently.
# Offsets include full kernel reach on all four sides and the physical edge.
SAMPLES = [(x, 272) for x in (0, 4, 16, 271, 271.75, 272, 272.25, 273, 528, 540, 544)]
SAMPLES += [(x, y) for x in (4, 540) for y in (0, 4, 540, 544)]
SAMPLES += [(x, 272) for x in (239.75, 240, 240.25, 303.75, 304, 304.25)]


def fragment(residency, stride):
    text = FILTER.read_text(encoding='utf-8')
    def body(signature):
        start = text.index(signature)
        return text[start:text.index('\n}', start)+2]
    source = '#version 460 core\n'
    if residency:
        source += '#extension GL_ARB_sparse_texture2 : require\n'
    source += """
layout(binding=0) uniform sampler2D proj_shadow_atlas;
layout(binding=1) uniform sampler2D proj_shadow_trans_atlas;
layout(location=0) uniform vec2 origin;
layout(location=1) uniform float invSide;
layout(location=2) uniform bool checkPages;
layout(location=0) out vec4 result;
"""
    source += body('vec4 stSpotQuadTile(') + '\n' + body('vec3 stSampleTransTile(')
    source += '\nconst vec2 points[] = vec2[](' + ','.join(f'vec2({x},{y})' for x,y in SAMPLES) + ');\n'
    source += 'void main() {\n    ivec2 ij = ivec2(gl_FragCoord.xy);\n'
    if residency:
        # Only residency is defined here. Never use an uncommitted texel's value.
        source += """
    if (checkPages) {
        ivec2 p = ivec2(origin) + ij * PAGE_STRIDE;
        vec4 ignored;
        int d = sparseTexelFetchARB(proj_shadow_atlas, p, 0, ignored);
        int t = sparseTexelFetchARB(proj_shadow_trans_atlas, p, 0, ignored);
        result = vec4(float(sparseTexelsResidentARB(d)),float(sparseTexelsResidentARB(t)),0,0);
        return;
    }
"""
    source = source.replace("PAGE_STRIDE", f"ivec2({stride[0]},{stride[1]})")
    return source + """
    vec2 xy = points[ij.x];
    vec4 tile = vec4(origin + vec2(ij.y % 4, ij.y / 4)*544.,544.,invSide);
    vec2 uv = xy / tile.z;
    vec4 ref;
    vec2 f;
    bool edge = any(lessThan(xy,vec2(14))) || any(greaterThan(xy,vec2(530)));
    vec4 z = stSpotQuadTile(tile,uv,vec3(uv,.5),vec2(0),0.,0.,edge,ref,f);
    vec4 bw = vec4((1.-f.x)*f.y,f.x*f.y,f.x*(1.-f.y),(1.-f.x)*(1.-f.y));
    result = vec4(dot(vec4(greaterThanEqual(z,ref)),bw),
                  stSampleTransTile(tile,uv,.5,vec2(0),.01));
}
"""


def measure(ctx):
    fn = ctx['fn']
    def check(label):
        err = ctx['gl'].glGetError()
        require(err == 0, f'{label} GL error {err:#x}')
    def limit(key):
        result = I()
        fn('glGetIntegerv',None,U,P)(key,C.byref(result))
        return result.value
    string = fn('glGetStringi',C.c_char_p,U,U)
    extensions = {string(0x1F03,i) for i in range(limit(0x821D))}
    require(b'GL_ARB_sparse_texture' in extensions, 'GL_ARB_sparse_texture unavailable')
    residency = b'GL_ARB_sparse_texture2' in extensions
    limits = dict(texture=limit(0x0D33),sparse=limit(0x9198),
                  framebuffer_width=limit(0x9315),framebuffer_height=limit(0x9316))
    side = min(32768, 1 << (min(limits.values()).bit_length()-1))
    require(side >= 2*BLOCK, 'insufficient sparse texture extent')
    check('capabilities')
    internal = fn('glGetInternalformativ',None,U,U,U,I,P)
    def pages(fmt):
        n = I()
        internal(TEX,fmt,PAGE_COUNT,1,C.byref(n))
        require(0<n.value<256, 'no sparse format support')
        axes = [(I*n.value)() for _ in range(3)]
        for i,axis in enumerate(axes):
            internal(TEX,fmt,0x9195+i,n.value,axis)
        check('page sizes')
        for index,(x,y,z) in enumerate(zip(*axes)):
            if x>0 and y>0 and 128%x==0 and 128%y==0 and z==1:
                return dict(index=index,xyz=[x,y,z],per_block=(BLOCK//x)*(BLOCK//y))
        raise RuntimeError('no sparse geometry matching 128 alignment')
    depth_page, tint_page = pages(D32F), pages(RGBA16)
    # Each page size divides 128. Use the finest supported grid per axis
    # to exercise every physical page, including mismatched format geometry.
    stride = [min(depth_page['xyz'][i],tint_page['xyz'][i]) for i in (0,1)]
    columns, rows = [BLOCK//s for s in stride]
    textures, fbos, vao = (U*5)(), (U*3)(), U()
    fn('glCreateTextures',None,U,I,P)(TEX,len(textures),textures)
    fn('glCreateFramebuffers',None,I,P)(len(fbos),fbos)
    fn('glCreateVertexArrays',None,I,P)(1,C.byref(vao))
    fn('glBindVertexArray',None,U)(vao)
    fixed, live = textures[:2], textures[2:4]
    parameter = fn('glTextureParameteri',None,U,U,I)
    storage = fn('glTextureStorage2D',None,U,I,U,I,I)
    def get(tex,key):
        value = I()
        fn('glGetTextureParameteriv',None,U,U,P)(tex,key,C.byref(value))
        check('sparse parameter')
        return value.value
    attach = fn('glNamedFramebufferTexture',None,U,U,U,I)
    def complete(fb):
        status = fn('glCheckNamedFramebufferStatus',U,U,U)(fb,FBO)
        require(status==0x8CD5, f'incomplete framebuffer {status:#x}')
    for fb,pair in zip(fbos,(fixed,live)):
        for t,fmt,page,attachment in zip(pair,(D32F,RGBA16),(depth_page,tint_page),(DEPTH,COLOR)):
            parameter(t,SPARSE,1)
            parameter(t,PAGE_INDEX,page['index'])
            require(get(t,SPARSE)==1, 'refuse dense allocation')
            storage(t,1,fmt,side,side)
            require(get(t,LEVELS)==1, 'unexpected mip tail')
            for key in (0x2800,0x2801):
                parameter(t,key,0x2600 if fmt==D32F else 0x2601)
            for key in (0x2802,0x2803):
                parameter(t,key,0x812F)
            parameter(t,0x813D,0)
            if fmt==D32F:
                parameter(t,0x884C,0)
            attach(fb,attachment,t,0)
        complete(fb)
    storage(textures[4],1,0x8814,max(len(SAMPLES),columns),max(16,rows))
    attach(fbos[2],COLOR,textures[4],0)
    complete(fbos[2])
    check('FBO setup')
    vertex = (0x8B31,VERT)
    source = fragment(residency,stride)
    sample = ctx['program']([vertex,(0x8B30,source)])
    avatar = ctx['program']([vertex,(0x8B30,'#version 460 core\nvoid main() {}')])
    bind = fn('glBindFramebuffer',None,U,U)
    unit = fn('glBindTextureUnit',None,U,U)
    viewport = fn('glViewport',None,I,I,I,I)
    scissor = fn('glScissor',None,I,I,I,I)
    enable,disable = [fn('gl'+name,None,U) for name in ('Enable','Disable')]
    clear = fn('glClearBufferfv',None,U,I,P)
    draw = fn('glDrawArrays',None,U,I,I)
    read = fn('glReadPixels',None,I,I,I,I,U,U,P)
    copy = fn('glCopyImageSubData',None,U,U,I,I,I,I,U,U,I,I,I,I,I,I,I)
    reserve = fn('glTexPageCommitmentARB',None,U,I,I,I,I,I,I,I,B)
    fn('glProgramUniform1f',None,U,I,F)(sample,1,1./side)
    def lookup(pair,start,probe=False):
        bind(FBO,fbos[2])
        ctx['use'](sample)
        width,height = (columns,rows) if probe else (len(SAMPLES),16)
        viewport(0,0,width,height)
        fn('glUniform2f',None,I,F,F)(0,start,start)
        if residency:
            fn('glUniform1i',None,I,I)(2,int(probe))
        for i,t in enumerate(pair):
            unit(i,t)
        draw(4,0,3)
        result = np.empty((height,width,4),'f4')
        read(0,0,width,height,0x1908,0x1406,result.ctypes.data)
        unit(0,0)
        unit(1,0)
        check('lookup')
        return result
    events = []
    def commit(start,on):
        bind(FBO,0)
        for t in textures[:4]:
            unit(0,t)
            reserve(TEX,0,start,start,0,BLOCK,BLOCK,1,int(on))
            check('page commitment')
        unit(0,0)
        if residency:
            for pair in (fixed,live):
                require(np.all(lookup(pair,start,True)[:,:,:2]==int(on)), 'incorrect page residency')
        events.append([start,on])
    def publish(start,n=BLOCK):
        bind(FBO,0)
        for src,dst in zip(fixed,live):
            copy(src,TEX,0,start,start,0,dst,TEX,0,start,start,0,n,n,1)
        check('image copies')
    def occlude(start):
        bind(FBO,fbos[1])
        q = start+3*TILE
        viewport(q,q,TILE,TILE)
        enable(SCISSOR)
        scissor(q+240,q+160,64,224)
        enable(ZTEST)
        mask = fn('glColorMask',None,B,B,B,B)
        mask(0,0,0,0)
        ctx['use'](avatar)
        draw(4,0,3)
        mask(1,1,1,1)
        disable(ZTEST)
        disable(SCISSOR)
        check('dynamic occluder')

    def paint(start,version):
        depth = np.full((BLOCK,BLOCK),.75,'f4')
        tint = np.empty((BLOCK,BLOCK,4),'u2')
        bind(FBO,fbos[0])
        complete(fbos[0])
        complete(fbos[1])
        enable(SCISSOR)
        def fill(x,y,w,h,z,rgba):
            scissor(start+x,start+y,w,h)
            clear(0x1801,0,C.byref(F(z)))
            clear(0x1800,0,(F*4)(*(v/3 for v in rgba)))
            depth[y:y+h,x:x+w] = z
            tint[y:y+h,x:x+w] = np.array(rgba,'u2')*21845
        fill(0,0,BLOCK,BLOCK,.75,(3,version,2,1))
        for row in range(4):
            for col in range(4):
                fill(col*TILE+((row+version)%2)*272,row*TILE,272,TILE,.25,(version,2,0,1))
        disable(SCISSOR)
        check('scissored clear')
        return depth,tint
    def expected(depth,tint):
        # Independent texel-centre reference, clamped within each tile.
        result = np.zeros((16,len(SAMPLES),4))
        for cell in range(16):
            for i,(x,y) in enumerate(SAMPLES):
                for a in (floor(x-.5),floor(x-.5)+1):
                    for b in (floor(y-.5),floor(y-.5)+1):
                        u = (cell%4)*TILE + min(TILE-1,max(0,a))
                        v = (cell//4)*TILE + min(TILE-1,max(0,b))
                        w = (1-abs(x-a-.5))*(1-abs(y-b-.5))
                        result[cell,i,0] += w*(depth[v,u]>=.5)
                        result[cell,i,1:] += w*(tint[v,u,:3]/65535.)
        return result
    verified = []
    def verify(start,data,stage,moving=False):
        for fb,pair,name in zip(fbos,(fixed,live),('fixed','live')):
            depth,tint = data
            if moving and name=='live':
                depth = depth.copy()
                q = 3*TILE
                region = depth[q+160:q+384,q+240:q+304]
                np.minimum(region,.375,out=region)
                require(np.count_nonzero(depth!=data[0])==32*224, 'missing positive occluder control')
            bind(FBO,fb)
            for image,layout,kind in ((depth,0x1902,0x1406),(tint,0x1908,0x1403)):
                raw = np.empty_like(image)
                read(start,start,BLOCK,BLOCK,layout,kind,raw.ctypes.data)
                check('readback')
                require(np.array_equal(raw,image),f'{stage} {name} raw mismatch {layout:#x}')
            measured = lookup(pair,start)
            delta = float(np.max(np.abs(measured-expected(depth,tint))))
            require(delta<.00005,f'{stage} {name} lookup mismatch {delta}')
            verified.append(dict(stage=stage,layer=name,origin=start,max_error=delta,
                                 step=measured[15,3:8,0].tolist()))
    high = side-BLOCK
    commit(0,True)
    commit(high,True)
    low = paint(0,0)
    publish(0)
    upper = paint(high,1)
    publish(high)
    verify(0,low,'initial')
    verify(high,upper,'initial')
    occlude(high)
    verify(high,upper,'avatar',True)
    publish(high+3*TILE,TILE)
    verify(high,upper,'restored')
    commit(high,False)
    verify(0,low,'neighbour released')
    commit(high,True)
    # Recommitment provides storage, never assume its contents survived.
    upper = paint(high,2)
    publish(high)
    verify(high,upper,'republished')
    verify(0,low,'neighbour republished')
    commit(high,False)
    commit(0,False)
    check('teardown')
    return dict(spdx='GPL-3.0-or-later',device=ctx['get_string'](0x1F01).decode(),
                gl=ctx['get_string'](0x1F02).decode(),limits=limits,side=side,mip_levels=1,
                sparse_texture2_residency_checks=residency,depth=depth_page,rgba16=tint_page,
                tile=TILE,interior=INTERIOR,guard=GUARD,block=BLOCK,peak_payload_bytes=2*BLOCK**2*24,
                diagonal_origins_and_commit=events,fragment_sha256=sha(source.encode()),
                raw_texel_pairs_checked=len(verified)*BLOCK**2,raw_mismatches=0,
                occluder_changed_depth_texels=32*224,
                residency_lattice=stride if residency else None,
                lookup_xy_in_tile=[list(p) for p in SAMPLES],
                filtered_samples=len(verified)*16*len(SAMPLES),results=verified,
                limits_of_proof='Synthetic scissored depth and tint steps and one live raster occluder. Tests the viewer gather and transmission primitives, excluding full PCSS, scene scheduling and timings.')


def run():
    with patch('sys.argv',['gl_test_context.py']):
        ctx = runpy.run_path(str(REPO/'scripts/perf/gl_test_context.py'))
    try:
        return measure(ctx)
    finally:
        ctx['gl'].wglMakeCurrent(None,None)
        ctx['gl'].wglDeleteContext(ctx['context'])
        ctx['user'].ReleaseDC(ctx['window'],ctx['hdc'])
        ctx['user'].DestroyWindow(ctx['window'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    flags = parser.add_mutually_exclusive_group()
    flags.add_argument('--record',action='store_true')
    flags.add_argument('--verify',action='store_true')
    args = parser.parse_args()
    result = run()
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    if args.verify:
        require(result==json.loads(TARGET.read_bytes()),'sparse shadow evidence changed')
    print(result['raw_texel_pairs_checked'],'D32F and RGBA16 pairs,',result['filtered_samples'],'filtered samples passed')
