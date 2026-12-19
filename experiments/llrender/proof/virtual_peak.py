# SPDX-License-Identifier: GPL-3.0-or-later
"""Offscreen capacity check using the conservative 854-face recorded envelope."""
import argparse
import ctypes as C
import json
import runpy
from unittest.mock import patch

from replay import require
from virtual_gpu import REPO, TARGET, TEX, D32F, RGBA16, SPARSE, LEVELS, U, I, P, B, F, TILE, BLOCK

OUT = TARGET.with_name('virtual-peak.json')
SIDE, BASE, FACES = 32768, 8192, 854
SLABS = (FACES+15)//16


def exercise(ctx,raster):
    fn = ctx['fn']
    get = fn('glGetIntegerv',None,U,P)
    def integer(key):
        value = I()
        get(key,C.byref(value))
        return value.value
    def clean(label):
        err = ctx['gl'].glGetError()
        require(err == 0,f'{label} GL error {err:#x}')
    string = fn('glGetStringi',C.c_char_p,U,U)
    extensions = {string(0x1f03,i) for i in range(integer(0x821d))}
    require({b'GL_NVX_gpu_memory_info',b'GL_ARB_sparse_texture'} <= extensions,'requires sparse and VRAM telemetry')
    blocks = [(x,y,BLOCK) for y in range(0,SIDE-BLOCK+1,BLOCK)
              for x in range(0,SIDE-BLOCK+1,BLOCK) if x>=BASE or y>=BASE][:SLABS]
    regions = [(0,0,BASE)]+blocks
    total = sum(n*n*24 for _,_,n in regions)
    require(integer(0x9198)>=SIDE and integer(0x0d33)>=SIDE,'texture limit')
    require(integer(0x9049)*1024 >= total+(3<<30),'insufficient free VRAM for isolated run')
    clean('capacity')
    textures = (U*4)()
    fn('glGenTextures',None,I,P)(4,textures)
    bind = fn('glBindTexture',None,U,U)
    parameter = fn('glTexParameteri',None,U,U,I)
    storage = fn('glTexStorage2D',None,U,I,U,I,I)
    def prop(key):
        v=I()
        fn('glGetTexParameteriv',None,U,U,P)(TEX,key,C.byref(v))
        return v.value
    reserve = fn('glTexPageCommitmentARB',None,U,I,I,I,I,I,I,I,B)
    clear = fn('glClearTexSubImage',None,U,I,I,I,I,I,I,I,U,U,P)
    copy = fn('glCopyImageSubData',None,U,U,I,I,I,I,U,U,I,I,I,I,I,I,I)
    read = fn('glGetTextureSubImage',None,U,I,I,I,I,I,I,I,U,U,I,P)
    if raster:
        fbos = (U*2)()
        fn('glGenFramebuffers',None,I,P)(2,fbos)
        framebuffer = fn('glBindFramebuffer',None,U,U)
        attach = fn('glFramebufferTexture2D',None,U,U,U,U,I)
        clip = fn('glScissor',None,I,I,I,I)
        clearfv = fn('glClearBufferfv',None,U,I,P)
        pixels = fn('glReadPixels',None,I,I,I,I,U,U,P)
    for t,fmt in zip(textures,[D32F,D32F,RGBA16,RGBA16]):
        bind(TEX,t)
        parameter(TEX,SPARSE,1)
        require(prop(SPARSE)==1,'sparse required')
        storage(TEX,1,fmt,SIDE,SIDE)
        require(prop(LEVELS)==1,'unexpected sparse mip tail')
        parameter(TEX,0x2801,0x2600)
        clean('storage')
    if raster:
        for i,fb in enumerate(fbos):
            framebuffer(0x8d40,fb)
            attach(0x8d40,0x8d00,TEX,textures[i],0)
            attach(0x8d40,0x8ce0,TEX,textures[i+2],0)
            require(fn('glCheckFramebufferStatus',U,U)(0x8d40)==0x8cd5,'incomplete FBO')
        fn('glEnable',None,U)(0x0c11)
    def planes(index):
        return [(textures[0],textures[1],0x1902,0x1406,F((index+1)/64)),
                (textures[2],textures[3],0x1908,0x1403,(C.c_ushort*4)(index+1,174,4096,65535))]
    def commit(region,on):
        x,y,n = region
        for t in textures:
            bind(TEX,t)
            reserve(TEX,0,x,y,0,n,n,1,int(on))
            clean('commitment')
    for index,region in enumerate(regions):
        commit(region,True)
        x,y,n = region
        for src,dst,fmt,typ,value in planes(index):
            if raster:
                framebuffer(0x8d40,fbos[0])
                clip(x,y,n,n)
                if fmt==0x1902:
                    clearfv(0x1801,0,C.byref(value))
                else:
                    clearfv(0x1800,0,(F*4)(*(v/65535 for v in value)))
            else:
                clear(src,0,x,y,0,n,n,1,fmt,typ,C.byref(value))
            copy(src,TEX,0,x,y,0,dst,TEX,0,x,y,0,n,n,1)
            clean('clear and copy')
    # Read only after every slab has been committed and filled. Exercise
    # each occupied slot in both physical layers, including the guard.
    checked = 0
    for index,(x,y,n) in enumerate(regions):
        for slot in range(1 if index==0 else min(16,FACES-(index-1)*16)):
            edge = (n if not index else TILE)-1
            u,v = x+(slot%4)*TILE,y+(slot//4)*TILE
            for src,dst,fmt,typ,value in planes(index):
                for t in (src,dst):
                    result=type(value)()
                    for offset in (0,16,edge-16,edge):
                        if raster:
                            framebuffer(0x8d40,fbos[int(t==dst)])
                            pixels(u+offset,v+offset,1,1,fmt,typ,C.byref(result))
                        else:
                            read(t,0,u+offset,v+offset,0,1,1,1,fmt,typ,C.sizeof(result),C.byref(result))
                        if bytes(result)!=bytes(value):
                            clean('readback')
                            raise ValueError(f'block {index} slot {slot} texture {t} xy {u+offset},{v+offset} '
                                             f'expected {bytes(value).hex()} got {bytes(result).hex()}')
                        checked+=1
        clean('readback')
    if raster:
        framebuffer(0x8d40,0)
        fn('glDeleteFramebuffers',None,I,P)(2,fbos)
    for region in reversed(regions):
        commit(region,False)
    fn('glDeleteTextures',None,I,P)(4,textures)
    clean('release')
    return dict(spdx='GPL-3.0-or-later',device=ctx['get_string'](0x1f01).decode(),
                gl=ctx['get_string'](0x1f02).decode(),extent=SIDE,dense_square=BASE,faces=FACES,
                slabs=SLABS,payload_bytes=total,readbacks=checked,mismatches=0,raster=raster,
                scope='One isolated GL context, full clears and fixed-to-live copies. Excludes scene assets and timing.')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    parser.add_argument('--raster',action='store_true')
    args=parser.parse_args()
    with patch('sys.argv',['gl_test_context.py']):
        ctx=runpy.run_path(str(REPO/'scripts/perf/gl_test_context.py'))
    try:
        result=exercise(ctx,args.raster)
    finally:
        ctx['gl'].wglMakeCurrent(None,None)
        ctx['gl'].wglDeleteContext(ctx['context'])
        ctx['user'].ReleaseDC(ctx['window'],ctx['hdc'])
        ctx['user'].DestroyWindow(ctx['window'])
    if args.record:
        output=OUT.with_name('virtual-peak-raster.json') if args.raster else OUT
        output.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8',newline='\n')
    print(result)
