# SPDX-License-Identifier: GPL-3.0-or-later
"""Check that changing the dither origin cannot change local shadow depth."""
import argparse
import ctypes as C
import json
from pathlib import Path
import runpy
from unittest.mock import patch

import numpy as np

from replay import require, sha

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
SHADERS = REPO/'indra/newview/app_settings/shaders/class1/deferred'
TARGET = HERE.parent/'evidence/local-origin.json'
N = 64
SHIFT = (128,64)
ORIGINS = [(0,0),SHIFT,(512,2048),(8128,8128),(-32767,-65535)]
# Fragment, minimum_alpha, shadow_solid_alpha, expected local threshold,
# whether the zero-cutoff control should be origin-sensitive.
CASES = {
    'avatar': ('avatarAlphaShadowF',.2,None,.2,True),
    'avatar_high_minimum': ('avatarAlphaShadowF',.98,None,.5,True),
    'avatar_mask': ('avatarAlphaMaskShadowF',.2,None,.2,True),
    'avatar_mask_high_minimum': ('avatarAlphaMaskShadowF',.98,None,.98,True),
    'legacy': ('shadowAlphaMaskF',.05,.98,.5,True),
    'legacy_fullbright': ('shadowAlphaMaskF',.05,.98,.5,True),
    'legacy_mask': ('shadowAlphaMaskF',.2,0.,.2,False),
    'legacy_transmission_depth': ('shadowAlphaMaskF',.98,.98,.98,False),
    'pbr': ('pbrShadowAlphaBlendF',.05,None,.5,True),
    'pbr_transmission_depth': ('pbrShadowAlphaBlendF',.98,None,.98,False)
}
# Test harness supplies the viewer's named varyings, one indexed diffuse
# texture and a non-constant, exactly representable hardware depth ramp.
VERT = """#version 460 core
out float pos_w;
out float target_pos_x;
out vec4 post_pos;
out vec4 vertex_color;
out vec2 vary_texcoord0;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(2.*p-1.,p.x-.5,1.);
    pos_w = 1.;
    target_pos_x = p.x;
    post_pos = gl_Position;
    vertex_color = vec4(1.);
    vary_texcoord0 = p;
}
"""
LOOKUP = """uniform sampler2D diffuseMap;
vec4 diffuseLookup(vec2 uv) { return texture(diffuseMap,uv); }
"""
U,I,P,F = C.c_uint,C.c_int,C.c_void_p,C.c_float


def measure(ctx):
    fn = ctx['fn']
    y,x = np.indices((N,N))
    levels = np.array([0,.04,.05,.1,.19,.2,.3,.49,np.nextafter(np.float32(.5),np.float32(0)),
                       .5,np.nextafter(np.float32(.5),np.float32(1)),.6,.8,.97,.98,1.],'f4')
    alpha = levels[(x+3*y)%len(levels)]
    depth = (.25+.5*(x+.5)/N).astype('f4')
    texels = np.ones((N,N,4),'f4')
    texels[:,:,3] = alpha
    vao,fb = U(),U()
    textures = (U*2)()
    fn('glCreateVertexArrays',None,I,P)(1,C.byref(vao))
    fn('glBindVertexArray',None,U)(vao)
    fn('glCreateTextures',None,U,I,P)(0x0DE1,2,textures)
    diffuse,z = textures
    storage = fn('glTextureStorage2D',None,U,I,U,I,I)
    storage(diffuse,1,0x8814,N,N)
    storage(z,1,0x8CAC,SHIFT[0]+N,SHIFT[1]+N)
    fn('glTextureSubImage2D',None,U,I,I,I,I,I,U,U,P)(diffuse,0,0,0,N,N,0x1908,0x1406,texels.ctypes.data)
    for param in (0x2800,0x2801):
        fn('glTextureParameteri',None,U,U,I)(diffuse,param,0x2600)
    fn('glBindTextureUnit',None,U,U)(0,diffuse)
    fn('glCreateFramebuffers',None,I,P)(1,C.byref(fb))
    fn('glNamedFramebufferTexture',None,U,U,U,I)(fb,0x8D00,z,0)
    fn('glNamedFramebufferDrawBuffer',None,U,U)(fb,0)
    fn('glNamedFramebufferReadBuffer',None,U,U)(fb,0)
    require(fn('glCheckNamedFramebufferStatus',U,U,U)(fb,0x8D40)==0x8CD5,'depth framebuffer')
    fn('glBindFramebuffer',None,U,U)(0x8D40,fb)
    fn('glEnable',None,U)(0x0B71)
    clear = fn('glClearBufferfv',None,U,I,P)
    viewport = fn('glViewport',None,I,I,I,I)
    draw = fn('glDrawArrays',None,U,I,I)
    read = fn('glGetTextureSubImage',None,U,I,I,I,I,I,I,I,U,U,I,P)
    locate = fn('glGetUniformLocation',I,U,C.c_char_p)
    one = fn('glUniform1f',None,I,F)
    two = fn('glUniform2f',None,I,F,F)
    rows,sources = {},{}
    for name,(stem,minimum,solid,threshold,dithers) in CASES.items():
        raw = (SHADERS/(stem+'.glsl')).read_bytes()
        sources[stem] = sha(raw)
        preamble = '#version 460 core\n#define STOCHASTIC_SHADOW_ALPHA 1\n'
        if solid is not None:
            preamble += LOOKUP
        if name=='legacy_fullbright':
            preamble += '#define IS_FULLBRIGHT 1\n'
        program = ctx['program']([(0x8B31,VERT),(0x8B30,preamble+raw.decode())])
        ctx['use'](program)
        def loc(key):
            value = locate(program,key.encode())
            require(value>=0,'inactive '+key)
            return value
        fn('glUniform1i',None,I,I)(loc('diffuseMap'),0)
        one(loc('minimum_alpha'),minimum)
        if solid is not None:
            one(loc('shadow_solid_alpha'),solid)
        if stem=='avatarAlphaShadowF':
            fn('glUniform4f',None,I,F,F,F,F)(loc('color'),1,1,1,1)
        cutoff,origin = loc('shadow_local_alpha_cutoff'),loc('shadow_tile_origin')
        def render(offset,where,limit):
            one(cutoff,limit)
            two(origin,*offset)
            viewport(*where,N,N)
            clear(0x1801,0,C.byref(F(1)))
            draw(4,0,3)
            out = np.empty((N,N),'f4')
            read(z,0,*where,0,N,N,1,0x1902,0x1406,out.nbytes,out.ctypes.data)
            require(ctx['gl'].glGetError()==0,'GL error '+name)
            require(np.all((out==1)|(out==depth)),'unexpected depth '+name)
            return out.view('u4')
        expected = np.where(alpha>=threshold,depth,np.float32(1)).view('u4')
        for where in ((0,0),SHIFT):
            for offset in ORIGINS:
                require(np.array_equal(render(offset,where,.5),expected),'local mismatch '+name)
        base = render((0,0),(0,0),0)
        require(np.array_equal(base,render(SHIFT,SHIFT,0)),'sun re-anchoring failed '+name)
        changes = [int(np.count_nonzero(render(offset,(0,0),0)!=base)) for offset in ORIGINS[1:]]
        require(all((n>0)==dithers for n in changes),'sun dither control '+name)
        rows[name] = dict(source=stem,minimum=minimum,solid=solid,local_threshold=threshold,
                          local_covered=int((alpha>=threshold).sum()),depth_sha256=sha(expected.tobytes()),
                          local_bit_mismatches=0,zero_cutoff_changes=changes)
    return dict(spdx='GPL-3.0-or-later',device=ctx['get_string'](0x1F01).decode(),
                gl=ctx['get_string'](0x1F02).decode(),sources=sources,side=N,local_cutoff=.5,
                viewports=[[0,0],list(SHIFT)],uniform_origins=list(map(list,ORIGINS)),
                local_depth_comparisons=2*len(ORIGINS)*len(CASES)*N*N,results=rows,
                method='Unmodified fragment bodies with STOCHASTIC_SHADOW_ALPHA. Compare D32F bits against a depth ramp and an analytic discard mask at two viewport positions. Zero cutoff changes the dither at fixed viewport. Moving both origins together restores the initial bits.',
                limits='Synthetic vertex inputs with unit colour and one nearest RGBA32F texture. This isolates fragment origin dependence. It does not measure viewer binding state, texture LOD, other programs or pass timing.')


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
        require(result==json.loads(TARGET.read_bytes()),'local origin evidence changed')
    print(result['local_depth_comparisons'],'local D32F checks passed')
    print({k:v['zero_cutoff_changes'] for k,v in result['results'].items()})
