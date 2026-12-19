# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare static local shadow vertices with the original GLSL 430 paths on WGL."""
import ctypes as C
from pathlib import Path
import runpy
from unittest.mock import patch

import numpy as np

from replay import require

ROOT = Path(__file__).resolve().parents[3]
SHADERS = ROOT/'indra/newview/app_settings/shaders/class1/deferred'
CASES = {
    'shadowV': (),
    'treeShadowV': ('LOCAL_TREE',),
    'shadowAlphaMaskV': ('LOCAL_MASK',),
    'pbrShadowAlphaMaskV': ('LOCAL_MASK','LOCAL_PBR'),
}
SIZE = 128
VERSION = '#version 430 core\n'
# The stubs make the index call observable and distinguish the PBR transform
# from animation alone. The real helpers and fragment coverage are out of scope.
INDEX = """
out float observed_index;
void passTextureIndex() { observed_index = 13.0; }
"""
TRANSFORM = """
vec2 texture_transform(vec2 uv, vec4 values[2], mat4 animation) {
    return (animation * vec4(uv, 0, 1)).xy * values[0].xy + values[1].zw;
}
"""
ANIMATION = np.array([[.75,-.25,0,.125],[.5,1.25,0,-.25],[0,0,1,0],[0,0,0,1]],'f4')
BASE = np.array([[1.5,.5,.75,.25],[.5,.25,-.375,.5]],'f4')


def scene(high):
    # Dyadic coordinates make the control exactly representable even when
    # premultiplied. At altitude the perspective Z row loses low bits in P*MV.
    center = np.array([91.5,135.25,3576.25] if high else [1.5,-2.25,.25],'f4')
    vertices = np.array([
        [-1.5,-1.25,-.25, .125,.25, 1,.5,.25,.125],
        [1.5,-1.25,.25, .875,.25, .25,1,.5,.375],
        [1.5,1.25,.5, .875,.75, .5,.25,1,.625],
        [-1.5,1.25,0, .125,.75, .75,.5,.25,.875],
    ],'f4')[[0,1,2,0,2,3]]
    vertices[:,:3] += center
    x,y,z = center
    view = np.array([[0,1,0,-y],[-1,0,0,x],[0,0,1,-z-4],[0,0,0,1]],'f4')
    # Keep the projection identical. The low bits of b survive at 4 m,
    # but disappear when folded into the translation near 3580 m.
    a,b = -65/64,-3277/16384
    projection = np.array([[1.25,0,.125,0],[0,1,-.125,0],[0,0,a,b],[0,0,-1,0]],'f4')
    return vertices,view,projection


def depth_target(ctx):
    fn,U,I,P = (ctx[k] for k in ('fn','U','I','P'))
    fb,depth = U(),U()
    fn('glCreateTextures',None,U,I,P)(0x0DE1,1,C.byref(depth))
    fn('glTextureStorage2D',None,U,I,U,I,I)(depth,1,0x8CAC,SIZE,SIZE)
    fn('glCreateFramebuffers',None,I,P)(1,C.byref(fb))
    fn('glNamedFramebufferTexture',None,U,U,U,I)(fb,0x8D00,depth,0)
    fn('glNamedFramebufferDrawBuffer',None,U,U)(fb,0)
    fn('glNamedFramebufferReadBuffer',None,U,U)(fb,0)
    require(fn('glCheckNamedFramebufferStatus',U,U,U)(fb,0x8D40)==0x8CD5,'depth framebuffer')
    fn('glBindFramebuffer',None,U,U)(0x8D40,fb)
    fn('glEnable',None,U)(0x0B71)
    fn('glViewport',None,I,I,I,I)(0,0,SIZE,SIZE)


def capture(ctx,stem,local,vertices,view,projection):
    fn,U,I,P,S = (ctx[k] for k in ('fn','U','I','P','S'))
    flags = CASES[stem]
    source = VERSION
    if local:
        source += ''.join(f'#define {flag} 1\n' for flag in flags)
    source += (SHADERS/('localShadow.vert' if local else stem+'.glsl')).read_text(encoding='utf-8')
    outputs = dict(gl_Position=4)
    attributes = dict(position=(3,0))
    if flags:
        outputs.update(vary_texcoord0=2)
        attributes.update(texcoord0=(2,3))
    if 'LOCAL_MASK' in flags:
        outputs.update(post_pos=4,target_pos_x=1,vertex_color=4,observed_index=1)
        attributes.update(diffuse_color=(4,5))
        source += INDEX
    if 'LOCAL_PBR' in flags:
        source += TRANSFORM
    prog = ctx['program']([(0x8B31,source),(0x8B30,VERSION+'void main() {}')])
    names = (C.c_char_p*len(outputs))(*(name.encode() for name in outputs))
    fn('glTransformFeedbackVaryings',None,U,I,P,U)(prog,len(names),names,0x8C8C)
    ctx['link'](prog)
    status = I()
    ctx['program_iv'](prog,0x8B82,C.byref(status))
    require(status.value,'transform feedback link '+stem)
    ctx['use'](prog)

    def location(name,api='glGetUniformLocation'):
        index = fn(api,I,U,C.c_char_p)(prog,name.encode())
        require(index>=0,f'{stem} inactive {name}')
        return index

    def matrix(name,m):
        fn('glUniformMatrix4fv',None,I,I,C.c_ubyte,P)(location(name),1,1,m.ctypes.data)

    if local:
        matrix('modelview_matrix',view)
        matrix('projection_matrix',projection)
    else:
        matrix('modelview_projection_matrix',projection@view)
    if flags:
        matrix('texture_matrix0',ANIMATION)
    if 'LOCAL_MASK' in flags:
        fn('glUniform1f',None,I,C.c_float)(location('shadow_target_width'),SIZE)
    if 'LOCAL_PBR' in flags:
        fn('glUniform4fv',None,I,I,P)(location('texture_base_color_transform[0]'),2,BASE.ctypes.data)

    vao = U()
    buffers = (U*2)()
    fn('glCreateVertexArrays',None,I,P)(1,C.byref(vao))
    fn('glBindVertexArray',None,U)(vao)
    fn('glCreateBuffers',None,I,P)(2,buffers)
    data = np.empty((len(vertices),sum(outputs.values())),'f4')
    storage = fn('glNamedBufferStorage',None,U,S,P,U)
    storage(buffers[0],vertices.nbytes,vertices.ctypes.data,0)
    storage(buffers[1],data.nbytes,None,0)
    fn('glBindBuffer',None,U,U)(0x8892,buffers[0])
    for name,(count,offset) in attributes.items():
        slot = location(name,'glGetAttribLocation')
        fn('glVertexAttribPointer',None,U,I,U,C.c_ubyte,I,P)(
            slot,count,0x1406,0,vertices.strides[0],4*offset)
        fn('glEnableVertexAttribArray',None,U)(slot)
    fn('glBindBufferBase',None,U,U,U)(0x8C8E,0,buffers[1])
    fn('glClearBufferfv',None,U,I,P)(0x1801,0,C.byref(C.c_float(1)))
    fn('glBeginTransformFeedback',None,U)(4)
    fn('glDrawArrays',None,U,I,I)(4,0,len(vertices))
    fn('glEndTransformFeedback',None)()
    fn('glGetNamedBufferSubData',None,U,S,S,P)(buffers[1],0,data.nbytes,data.ctypes.data)
    depth = np.empty((SIZE,SIZE),'f4')
    fn('glReadPixels',None,I,I,I,I,U,U,P)(0,0,SIZE,SIZE,0x1902,0x1406,depth.ctypes.data)
    fn('glDeleteBuffers',None,I,P)(2,buffers)
    fn('glDeleteVertexArrays',None,I,P)(1,C.byref(vao))
    ctx['use'](0)
    fn('glDeleteProgram',None,U)(prog)
    require(ctx['gl'].glGetError()==0 and np.isfinite(data).all(),'invalid capture '+stem)
    require(np.count_nonzero(depth<1)>1000 and np.unique(depth).size>10,'missing depth ramp '+stem)
    fields = np.split(data,np.cumsum(list(outputs.values()))[:-1],axis=1)
    return dict(zip(outputs,fields,strict=True),depth=depth)


def compare(ctx,high):
    vertices,view,projection = scene(high)
    # Round each product before addition, as required by the precise GLSL path.
    def apply(m,v):
        return np.sum(m[None,:,:]*v[:,None,:],axis=2,dtype='f4')
    points = np.column_stack((vertices[:,:3],np.ones(len(vertices),'f4')))
    clip = apply(projection,apply(view,points))
    uv = vertices[:,3:5]@ANIMATION[:2,:2].T+ANIMATION[:2,3]
    for stem,flags in CASES.items():
        old,new = [capture(ctx,stem,local,vertices,view,projection) for local in (False,True)]
        if not flags:
            opaque = new
            changed = int(np.count_nonzero(old['depth']!=new['depth']))
            require(bool(changed)==high,'depth control lacks precision contrast')
        def exact(key,expected):
            require(np.array_equal(new[key].view('u4'),expected.view('u4')),
                    f'{stem} {key} mismatch, high={high}')
        for key in old:
            if not high or key in ('vary_texcoord0','vertex_color','observed_index'):
                exact(key,old[key])
        exact('gl_Position',clip)
        exact('gl_Position',opaque['gl_Position'])
        exact('depth',opaque['depth'])
        if flags:
            exact('vary_texcoord0',uv*BASE[0,:2]+BASE[1,2:] if 'LOCAL_PBR' in flags else uv)
        if 'LOCAL_MASK' in flags:
            exact('vertex_color',vertices[:,5:])
            exact('post_pos',clip)
            exact('target_pos_x',clip[:,:1]*np.float32(.5*(SIZE-1)))
            exact('observed_index',np.full((len(vertices),1),13,'f4'))
    print('High' if high else 'Low','altitude, 4 paths passed,',
          int(np.count_nonzero(opaque['depth']<1)),'covered pixels,',changed,'changed opaque D32F samples')
    return opaque


def run():
    require(__debug__,'WGL harness requires Python assertions')
    with patch('sys.argv',['gl_test_context.py']):
        ctx = runpy.run_path(str(ROOT/'scripts/perf/gl_test_context.py'))
    try:
        depth_target(ctx)
        low,high = compare(ctx,False),compare(ctx,True)
        for key in ('gl_Position','depth'):
            require(np.array_equal(low[key].view('u4'),high[key].view('u4')),
                    'translation changed corrected '+key)
    finally:
        ctx['gl'].wglMakeCurrent(None,None)
        ctx['gl'].wglDeleteContext(ctx['context'])
        ctx['user'].ReleaseDC(ctx['window'],ctx['hdc'])
        ctx['user'].DestroyWindow(ctx['window'])


if __name__=='__main__':
    run()
