# SPDX-License-Identifier: GPL-3.0-or-later
"""Offscreen Windows GL 4.6 pixel gate for one in-place stochastic indexed draw.

Run from the repository root with Python and NumPy. --record saves aggregates
only. The fixture submits the two API calls independently, without a viewer.
"""
import argparse
import ctypes as C
import hashlib
import json
from pathlib import Path
import re
import runpy
from unittest.mock import patch

import numpy as np

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
NEWVIEW = ROOT/'indra/newview'
SHADERS = NEWVIEW/'app_settings/shaders/class1'
I, U, P, F, S = C.c_int, C.c_uint, C.c_void_p, C.c_float, C.c_ssize_t
W, H, N = 70, 37, 8
FB, C0, C1, DEPTH = 0x8D40, 0x8CE0, 0x8CE1, 0x8D00
D24, RGBA16F, RG16F, RGBA32F = 0x81A6, 0x881A, 0x822F, 0x8814
RGBA, FLOAT, UINT, USHORT = 0x1908, 0x1406, 0x1405, 0x1403
BLEND, ZTEST, OFFSET = 0x0BE2, 0x0B71, 0x8037
VERT, FRAG = 0x8B31, 0x8B30
HEADER = '#version 460 core\n'
SCREEN = HEADER + """
void main(){
    vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);
    gl_Position=vec4(p*2.-1.,0.,1.);
}"""
# Keep the real material, texture coordinates, skinning, coverage and rank.
# The scene has no clip planes or atmosphere.
NEUTRAL = HEADER + """
void mirrorClip(vec3 p){}
void waterClip(vec3 p){}
void calcAtmosphericVars(vec3 p,vec3 d,float k,out vec3 s,out vec3 a,out vec3 b,out vec3 t)
{ s=a=b=vec3(0); t=vec3(1); }
vec4 applySkyAndWaterFog(vec3 p,vec3 b,vec3 t,vec4 c){ return c; }
"""
# Present one output pixel per sample. No blit or hardware colour resolve.
LANES = HEADER + """
uniform sampler2DMS trans, depths, accum;
layout(location=0) out vec4 meta;
layout(location=1) out vec4 rgba;
void main(){
    ivec2 p=ivec2(gl_FragCoord.xy);
    int s=p.x%8;
    p.x/=8;
    meta=vec4(texelFetch(trans,p,s).rg,texelFetch(depths,p,s).r,0.);
    rgba=texelFetch(accum,p,s);
}"""


def require(condition, detail):
    if not condition:
        raise AssertionError(detail)


def mask_table():
    # The existing standalone generator checks the mask words AND blue noise
    # against the reference hashes in llstochastichistory_test.cpp.
    path = ROOT/'scripts/perf/test_alpha_stochastic.py'
    source = path.read_text(encoding='utf-8')
    data = dict(root=ROOT)
    section = source[source.index('# ---- the mask table'):source.index('# ---- the Python model')]
    exec(compile(section, str(path), 'exec'), data)
    return np.array(data['tables_tex'][N], dtype='u4').reshape(N+3, 2048)


def compare(ctx):
    fn, program, use = ctx['fn'], ctx['program'], ctx['use']
    def integer(key):
        n = I()
        fn('glGetIntegerv', None, U, P)(key, C.byref(n))
        return n.value
    require((integer(0x821B), integer(0x821C)) >= (4,6) and
            integer(0x9126) & 1 and integer(0x821E) & 2, 'requires 4.6 core debug')

    hashes = {}
    def shader(path, defines=''):
        text = (SHADERS/path).read_text(encoding='utf-8')
        hashes[path] = hashlib.sha256(text.encode()).hexdigest()
        return HEADER + defines + text

    def fullbright(rigged, coverage):
        defines = '#define IS_ALPHA 1\n#define MAX_JOINTS_PER_MESH_OBJECT 110\n'
        if rigged:
            defines += '#define HAS_SKIN 1\n'
        if coverage:
            defines += '#define ALPHA_STOCHASTIC 1\n'
        stages = [(VERT, shader('deferred/fullbrightV.glsl', defines)),
                  (VERT, shader('objects/nonindexedTextureV.glsl')),
                  (VERT, HEADER+'void calcAtmospherics(vec3 p){}'),
                  (FRAG, shader('deferred/fullbrightF.glsl', defines)),
                  (FRAG, shader('environment/srgbF.glsl')), (FRAG, NEUTRAL)]
        if rigged:
            stages.append((VERT, shader('avatar/objectSkinV.glsl', defines)))
        if coverage:
            stages.extend([(FRAG, shader('deferred/alphaStochasticF.glsl')),
                           (FRAG, shader('deferred/stochasticSampleF.glsl'))])
        p = program(stages)
        names = [b'position', b'diffuse_color', b'texcoord0'] + ([b'weight4'] if rigged else [])
        for slot, name in enumerate(names):
            fn('glBindAttribLocation', None, U, U, C.c_char_p)(p, slot, name)
        ctx['link'](p)
        linked = I()
        ctx['program_iv'](p, 0x8B82, C.byref(linked))
        require(linked.value and all(fn('glGetAttribLocation', I, U, C.c_char_p)(p, name) == slot
                                     for slot, name in enumerate(names)), 'vertex interface')
        return p

    materials = {(r, a): fullbright(r, a) for r in (False, True) for a in (False, True)}
    expand = program([(VERT, SCREEN), (FRAG, shader('deferred/alphaStochasticExpandF.glsl'))])
    current = program([(VERT, SCREEN), (FRAG, shader('deferred/alphaStochasticCurrentF.glsl'))])
    inspect = program([(VERT, SCREEN), (FRAG, LANES)])
    def image(fmt, width=W, height=H, samples=False, data=None, layout=RGBA, kind=FLOAT):
        t = U()
        fn('glCreateTextures', None, U, I, P)(0x9100 if samples else 0x0DE1, 1, C.byref(t))
        if samples:
            fn('glTextureStorage2DMultisample', None, U,I,U,I,I,C.c_ubyte)(t,N,fmt,width,height,1)
        else:
            fn('glTextureStorage2D', None, U,I,U,I,I)(t,1,fmt,width,height)
            for key in (0x2800,0x2801):
                fn('glTextureParameteri', None,U,U,I)(t,key,0x2600)
            if data is not None:
                fn('glTextureSubImage2D', None,U,I,I,I,I,I,U,U,P)(
                    t,0,0,0,width,height,layout,kind,data.ctypes.data)
        return t.value

    def framebuffer(colors, depth=None):
        f = U()
        fn('glCreateFramebuffers', None,I,P)(1,C.byref(f))
        attach = fn('glNamedFramebufferTexture', None,U,U,U,I)
        for i, t in enumerate(colors):
            attach(f, C0+i, t, 0)
        if depth:
            attach(f, DEPTH, depth, 0)
        slots = (U*len(colors))(*range(C0,C0+len(colors)))
        fn('glNamedFramebufferDrawBuffers', None,U,I,P)(f,len(colors),slots)
        require(fn('glCheckNamedFramebufferStatus', U,U,U)(f,FB)==0x8CD5, 'incomplete framebuffer')
        return f.value

    def buffer(data):
        b = U()
        fn('glCreateBuffers', None,I,P)(1,C.byref(b))
        fn('glNamedBufferStorage', None,U,S,P,U)(b,data.nbytes,data.ctypes.data,0)
        return b.value

    def read(t, width):
        pixels = np.empty((H,width,4), dtype='f4')
        fn('glGetTextureImage', None,U,I,U,U,I,P)(t,0,RGBA,FLOAT,pixels.nbytes,pixels.ctypes.data)
        require(np.isfinite(pixels).all(), 'non-finite sample')
        return pixels

    # A full-height foreground strip and a shallow opaque plane behind the panes.
    y,x = np.indices((H,W))
    z = np.where(x < 13, .11, .83 + y*.0005).astype('f4')
    opaque = image(D24, data=z, layout=0x1902)
    y,x = np.indices((8,8))
    texels = np.stack([40+x*29,245-y*17,105+y*14,40+(x*19+y*11)%214],axis=-1).astype('u1')
    diffuse = image(0x8058,8,8,data=texels,kind=0x1401)
    masks = image(0x8236,2048,N+3,data=mask_table(),layout=0x8D94,kind=UINT)
    accum, trans, depth = [image(fmt,samples=True) for fmt in (RGBA16F, RG16F, D24)]
    ms = framebuffer([accum,trans],depth)
    raw = [image(RGBA32F,W*N) for _ in range(2)]
    samples = framebuffer(raw)
    measured = [image(fmt) for fmt in (RGBA16F,RGBA16F,0x8229)]
    output = framebuffer(measured)

    idx = fn('glGetUniformLocation', I,U,C.c_char_p)
    def loc(p, key):
        where = idx(p,key.encode())
        require(where >= 0, 'missing '+key)
        return where
    def uniform(p, key, value):
        fn('glUniform1i', None,I,I)(loc(p,key),value)
    def bind(p, pairs):
        for slot, (key, t) in enumerate(pairs):
            fn('glBindTextureUnit',None,U,U)(slot,t)
            uniform(p,key,slot)

    target = fn('glBindFramebuffer',None,U,U)
    viewport = fn('glViewport',None,I,I,I,I)
    draw = fn('glDrawArrays',None,U,I,I)
    enable, disable = fn('glEnable',None,U), fn('glDisable',None,U)
    clear = fn('glClearBufferfv',None,U,I,P)
    blend = fn('glBlendFuncSeparate',None,U,U,U,U)
    depthmask = fn('glDepthMask',None,C.c_ubyte)
    depthfunc = fn('glDepthFunc',None,U)
    drawbuffer = fn('glDrawBuffer',None,U)
    offset = fn('glPolygonOffset',None,F,F)
    reference = fn('glDrawRangeElements',None,U,U,U,I,U,P)
    candidate = fn('glDrawElementsBaseVertex',None,U,I,U,P,I)
    matrix = fn('glUniformMatrix4fv',None,I,I,C.c_ubyte,P)
    joints = fn('glUniformMatrix3x4fv',None,I,I,C.c_ubyte,P)
    rank_header = (NEWVIEW/'llstochasticlayerrank.h').read_text(encoding='utf-8')
    def units(name):
        return float(re.search(r'constexpr float UNITS_'+name+r'\s*=\s*([0-9.-]+)f;',rank_header)[1])
    rank_step = units('PER_RANK')
    phase_bias = [units('DEPTH'),units('DEPTH'),units('ACCUM')]
    identity = np.eye(4,dtype='f4')
    bones = np.tile(identity[:3],(2,1,1))
    bones[0,0,3], bones[1,1,3] = .09, -.12
    palette = np.concatenate((np.tile(identity[:3],(2,1,1)),bones))
    fn('glBindBufferBase',None,U,U,U)(0x90D2,0,buffer(palette))
    require(ctx['gl'].glGetError()==0,'GL setup')

    # Rigged layers 0/1 then static layers 2/3. Each pair is coincident.
    # Absolute indices already include mStart. Keep the wrong offsets and
    # nonzero base-vertex controls entirely inside allocated storage.
    def geometry(bits):
        stride, kind = (2, USHORT) if bits==16 else (4, UINT)
        start, first = (9,12) if bits==16 else (65543,65548)
        v = np.zeros((start+40,13),dtype='f4')
        v[:,9] = .5
        elements = np.zeros(first+48,dtype='u'+str(stride))
        colors = ((.9,.1,.4,.64),(.2,.8,.2,.77),(.4,.1,.9,.57),(.9,.7,.1,.81))
        for layer, tint in enumerate(colors):
            z = -.24 if layer<2 else .16
            dx = .09 if layer<2 else -.06
            b, k = start+layer*8, first+layer*12
            for j,(u,vv) in enumerate(((0,0),(1,0),(1,1),(0,1))):
                w = .25+.5*u
                v[b+j] = (u*1.52-.76+dx, vv*1.44-.72+dx, z+.04*u-.03*vv,
                          *tint, u,vv, w,2.-w,0,0)
            elements[k:k+6] = [b,b+1,b+2,b,b+2,b+3]
        vao = U()
        fn('glCreateVertexArrays',None,I,P)(1,C.byref(vao))
        fn('glBindVertexArray',None,U)(vao)
        fn('glVertexArrayVertexBuffer',None,U,U,U,S,I)(vao,0,buffer(v),0,v.strides[0])
        fn('glVertexArrayElementBuffer',None,U,U)(vao,buffer(elements))
        for i,(size,at) in enumerate(((3,0),(4,3),(2,7),(4,9))):
            fn('glEnableVertexArrayAttrib',None,U,U)(vao,i)
            fn('glVertexArrayAttribBinding',None,U,U,U)(vao,i,0)
            fn('glVertexArrayAttribFormat',None,U,U,I,U,C.c_ubyte,U)(vao,i,size,FLOAT,0,at*4)
        return stride, kind, start, first

    def render(scene, frame, route, fault=''):
        layers = {'static':(2,3),'uniform':(0,1),'ssbo':(0,1),'mixed':(0,1,2,3)}[scene]
        viewport(0,0,W,H)
        target(FB,ms)
        enable(0x809D)
        require(integer(0x80A9)==N, 'MSAA sample count')
        drawbuffer(C1)
        clear(0x1800,0,(F*4)(1,0,0,0))
        drawbuffer(C0)
        clear(0x1800,0,(F*4)(0,0,0,0))
        drawbuffer(0)
        enable(ZTEST)
        depthmask(1)
        depthfunc(0x0207)
        use(expand)
        bind(expand,[('depthMap',opaque)])
        draw(4,0,3)
        depthfunc(0x0203)
        enable(OFFSET)
        enable(BLEND)
        for phase in range(3):
            drawbuffer((C1,0,C0)[phase])
            depthmask(phase==1)
            if phase==0:
                blend(0,0x303,0,0x303)
            else:
                blend(0x302,1,1,1)
            for layer in layers:
                rigged = layer < 2
                p = materials[rigged,phase!=2]
                use(p)
                for key in ('modelview_matrix','projection_matrix','texture_matrix0'):
                    matrix(loc(p,key),1,0,identity.ctypes.data)
                if rigged:
                    joints(loc(p,'matrixPalette[0]'),2,0,bones.ctypes.data)
                    uniform(p,'skin_palette_offset',-1 if scene=='uniform' else (0 if fault=='palette' else 6))
                textures = [('diffuseMap',diffuse)]
                if phase!=2:
                    textures.append(('stoch_masks',masks))
                    uniform(p,'st_mode',phase+1)
                    uniform(p,'st_frame',frame + int(fault=='frame'))
                    uniform(p,'st_samples_hw',N)
                    uniform(p,'st_samples',N)
                    if phase==1:
                        seed = (-2056627311,347,20941,0x74c25fb)[layer]
                        uniform(p,'st_seed',seed + int(fault=='seed'))
                bind(p,textures)
                rank = 0 if fault=='rank' else layer%2
                offset(-1./256,phase_bias[phase]-rank_step*rank)
                b, k = start+layer*8, first+layer*12
                address = k*stride
                if route=='range' or (route!='all' and route!=(phase,layer)):
                    reference(4,b,b+3,6,kind,P(address))
                elif fault=='split':
                    # Recreating the second triangle as draw 2 resets gl_PrimitiveID.
                    candidate(4,3,kind,P(address),0)
                    candidate(4,3,kind,P(address+3*stride),0)
                elif fault!=('omit_total','omit_depth','omit_accum')[phase]:
                    candidate(4,6,kind,P(k if fault=='offset' else address),int(fault=='base'))
        disable(BLEND)
        disable(ZTEST)
        disable(OFFSET)
        disable(0x809D)
        target(FB,samples)
        viewport(0,0,W*N,H)
        use(inspect)
        bind(inspect,[('trans',trans), ('depths',depth), ('accum',accum)])
        draw(4,0,3)
        target(FB,output)
        viewport(0,0,W,H)
        use(current)
        bind(current,[('alpha_st_trans',trans), ('alpha_st_depth',depth),
                      ('alpha_st_accum',accum), ('depthMap',opaque)])
        uniform(current,'st_samples_hw',N)
        uniform(current,'st_samples',N)
        draw(4,0,3)
        meta, rgba = [read(t,W*N) for t in raw]
        cur, aux, mask = [read(t,W) for t in measured]
        require(ctx['gl'].glGetError()==0, f'GL fault in {scene} {frame} {route} {fault}')
        return {'total':meta[:,:,:2], 'depth':meta[:,:,2:3], 'accum':rgba,
                'current':cur, 'aux':aux, 'mask':mask[:,:,:1]}

    def delta(a,b):
        return {key:int(np.any(t.view('u4')!=b[key].view('u4'),axis=2).sum()) for key,t in a.items()}

    frames = [0,1,7,93]
    report = dict(spdx='GPL-3.0-or-later',gpu=ctx['get_string'](0x1F01).decode(),
                  driver=ctx['get_string'](0x1F02).decode(),context='4.6 core debug',size=[W,H],
                  samples=N,frames=frames,units_per_rank=rank_step,shaders=hashes,
                  reference='glDrawRangeElements(TRIANGLES, firstVertex, firstVertex+3, 6, type, firstIndex*stride)',
                  candidate='glDrawElementsBaseVertex(TRIANGLES, 6, type, firstIndex*stride, 0)',
                  scope='Single indexed TRIANGLES site, same VAO/IBO/program and fixed state. Real fullbright static, uniform and SSBO skin, total/depth/accumulation, current measurement. Neutral clipping and atmosphere. No viewer capture, temporal history, glow, batching or timing.',
                  counts='Bitwise unequal lanes for total RG, depth D24 and accumulation RGBA. Unequal pixels for current RGBA, auxiliary RGBA and draw mask. Negative controls deliberately alter the candidate.',
                  indices={})
    for bits in (16,32):
        stride, kind, start, first = geometry(bits)
        whole, single, refs = 0,0,{}
        for scene in ('static','uniform','ssbo','mixed'):
            digest = hashlib.sha256()
            for frame in frames:
                a = render(scene,frame,'range')
                for t in a.values():
                    digest.update(t.tobytes())
                # Reject a vacuous pass, a broken foreground test or a depth
                # field that never selected different samples in a pixel.
                depths = a['depth'].reshape(H,W,N)
                require(np.any(a['total'][...,0]<1) and np.any(a['accum'][...,3]>0) and
                        np.any(np.ptp(depths,axis=2)>.01) and np.any(a['mask']>0) and
                        not np.any(a['mask'][:,:13]), 'empty or invalid coverage')
                diff = delta(a,render(scene,frame,'all'))
                require(not any(diff.values()), f'{bits} {scene} frame {frame}: {diff}')
                whole += 1
                if scene=='mixed':
                    for phase in range(3):
                        for layer in range(4):
                            diff = delta(a,render(scene,frame,(phase,layer)))
                            require(not any(diff.values()),f'{bits} phase {phase} layer {layer}: {diff}')
                            single += 1
            refs[scene] = digest.hexdigest()
        require(refs['uniform']==refs['ssbo'], 'the two skinning controls disagree')
        a = render('mixed',7,'range')
        faults = {}
        for fault in ('offset','base','split','seed','rank','frame','palette',
                      'omit_total','omit_depth','omit_accum'):
            diff = delta(a,render('mixed',7,'all',fault))
            expected = {'omit_accum':'accum', 'omit_total':'total'}.get(fault,'depth')
            require(diff[expected]>0,f'insensitive negative control {bits} {fault}: {diff}')
            faults[fault] = diff
        report['indices'][str(bits)] = dict(first_vertex=start, first_index=first,
            first_byte_offset=stride*first, all_calls_pairs=whole, one_call_pairs=single,
            bitwise_differences=0, baseline_sha256=refs,negative_controls=faults)
    require(report['indices']['16']['baseline_sha256']==report['indices']['32']['baseline_sha256'],
            'index widths changed the scene')
    pairs = sum(r['all_calls_pairs']+r['one_call_pairs'] for r in report['indices'].values())
    report.update(image_pairs=pairs, lanes_per_multisample_target=pairs*W*H*N,
                  pixels_per_measurement_target=pairs*W*H)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    require(__debug__, 'run with assertions enabled for GL and mask-table checks')
    bootstrap = ROOT/'scripts/perf/gl_test_context.py'
    with patch('sys.argv',[str(bootstrap)]):
        ctx = runpy.run_path(str(bootstrap))
    dc, gl, user = ctx['hdc'],ctx['gl'],ctx['user']
    create = ctx['fn']('wglCreateContextAttribsARB',P,P,P,P)
    core = create(dc,None,(I*9)(0x2091,4,0x2092,6,0x9126,1,0x2094,1,0))
    try:
        require(core and gl.wglMakeCurrent(dc,core),'could not create GL 4.6 core debug')
        report = compare(ctx)
    finally:
        gl.wglMakeCurrent(None,None)
        if core:
            gl.wglDeleteContext(core)
        gl.wglDeleteContext(ctx['context'])
        user.ReleaseDC(ctx['window'],dc)
        user.DestroyWindow(ctx['window'])
    text = json.dumps(report,indent=2,allow_nan=False)+'\n'
    if args.record:
        (HERE.parent/'evidence/alpha-submission-gpu.json').write_bytes(text.encode('ascii'))
    print(text,end='')


if __name__ == '__main__':
    main()
