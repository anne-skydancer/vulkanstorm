# SPDX-License-Identifier: GPL-3.0-or-later
"""Isolate stochastic temporal alpha precision at the GL scene blend.

python -B experiments/llrender/proof/stochastic_blend.py [--record]

No viewer session. Use the working tree's current and composite programs.
The A/B comparison only changes which branch supplies the output alpha.
Separate controls use an RGBA32F scene or a direct destination factor.
"""
import argparse
from contextlib import redirect_stdout
import ctypes as C
import hashlib
import io
import json
from pathlib import Path
import runpy
from unittest.mock import patch

import numpy as np

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
SHADERS = ROOT/'indra/newview/app_settings/shaders/class1/deferred'
CONTEXT = ROOT/'scripts/perf/gl_test_context.py'
TARGET = HERE.parent/'evidence/stochastic-blend.json'
W, H, LEVELS = 1024, 64, 0x3c01
LANES = (8, 7, 3, 1)
U, I, P, F = C.c_uint, C.c_int, C.c_void_p, C.c_float
FB, COLOR, BLEND = 0x8D40, 0x8CE0, 0x0BE2
RGBA16F, RGBA32F, RG16F, R8 = 0x881A, 0x8814, 0x822F, 0x8229
VERTEX = """#version 460
void main() {
    gl_Position=vec4(gl_VertexID==1?3.:-1.,gl_VertexID==2?3.:-1.,0.,1.);
}
"""
# Every nonnegative half value through 1 is represented once in each
# 16-row group. The remainder is padding, excluded from all counts.
SEED = """#version 460
layout(location=0) out vec2 through;
layout(location=1) out vec4 accum;
void main() {
    uint id=uint(gl_FragCoord.x)+1024u*uint(gl_FragCoord.y);
    int lanes[4]=int[4](8,7,3,1);
    float t=unpackHalf2x16(min(id%16384u,0x3c00u)).x;
    through=vec2(gl_SampleID<lanes[id/16384u]?t:0.,0.);
    accum=vec4(0.,1./256.,1./32.,1.);
}
"""


def require(test, message):
    if not test:
        raise RuntimeError(message)


def names(create, n, *prefix):
    values = (U*n)()
    create(*prefix,n,values)
    return list(values)


def experiment(ctx, files):
    fn, use = ctx['fn'], ctx['use']
    create = fn('glCreateTextures',None,U,I,P)
    storage = fn('glTextureStorage2D',None,U,I,U,I,I)
    multisample = fn('glTextureStorage2DMultisample',None,U,I,U,I,I,C.c_ubyte)
    parameter = fn('glTextureParameteri',None,U,U,I)
    textures = names(create,2,0x9100)+names(create,6,0x0DE1)
    trans,accum,history,aux,mask,opaque,scene,probe = textures
    for t,fmt in [(trans,RG16F),(accum,RGBA16F)]:
        multisample(t,8,fmt,W,H,1)
    for t,fmt in [(history,RGBA16F),(aux,RGBA16F),(mask,R8),(opaque,RGBA16F),
                  (scene,RGBA16F),(probe,RGBA32F)]:
        storage(t,1,fmt,W,H)
        parameter(t,0x2801,0x2600)
        parameter(t,0x2800,0x2600)
    fn('glClearTexImage',None,U,I,U,U,P)(opaque,0,0x1908,0x1406,(F*4)(1,1,1,1))
    attach = fn('glNamedFramebufferTexture',None,U,U,U,I)
    status = fn('glCheckNamedFramebufferStatus',U,U,U)
    bind = fn('glBindFramebuffer',None,U,U)
    def framebuffer(*targets):
        fb, = names(fn('glCreateFramebuffers',None,I,P),1)
        for i,t in enumerate(targets):
            attach(fb,COLOR+i,t,0)
        n = len(targets)
        fn('glNamedFramebufferDrawBuffers',None,U,I,P)(fb,n,(U*n)(*range(COLOR,COLOR+n)))
        require(status(fb,FB)==0x8CD5, 'incomplete blend fixture')
        return fb
    seed_fb = framebuffer(trans,accum)
    current_fb = framebuffer(history,aux,mask)
    scene_fb, probe_fb = framebuffer(scene), framebuffer(probe)
    vao, = names(fn('glCreateVertexArrays',None,I,P),1)
    fn('glBindVertexArray',None,U)(vao)
    fn('glViewport',None,I,I,I,I)(0,0,W,H)
    enable = fn('glEnable',None,U)
    disable = fn('glDisable',None,U)
    draw = fn('glDrawArrays',None,U,I,I)
    clear = fn('glClearBufferfv',None,U,I,P)
    read = fn('glReadPixels',None,I,I,I,I,U,U,P)
    loc = fn('glGetUniformLocation',I,U,C.c_char_p)
    integer = fn('glProgramUniform1i',None,U,I,I)
    texture = fn('glBindTextureUnit',None,U,U)
    # Depth and extra do not participate in this zero-grain colour probe.
    # Supply valid textures of the right sampler types for both.
    inputs = dict(alpha_st_trans=trans,alpha_st_accum=accum,alpha_st_depth=trans,depthMap=opaque,
                  alpha_st_history=history,alpha_st_aux=aux,alpha_st_mask=mask,alpha_st_extra=aux)
    def program(*fragments):
        prog = ctx['program']([(0x8B31,VERTEX)]+[(0x8B30,'#version 460\n'+s) for s in fragments])
        for key,value in dict(st_samples_hw=8,st_samples=8,st_temporal=1,st_glow=0).items():
            integer(prog,loc(prog,key.encode()),value)
        for i,key in enumerate(inputs):
            integer(prog,loc(prog,key.encode()),i)
        fn('glProgramUniform1f',None,U,I,F)(prog,loc(prog,b'stoch_weight'),.125)
        return prog

    seed = ctx['program']([(0x8B31,VERTEX),(0x8B30,SEED)])
    current = program(files['alphaStochasticCurrentF.glsl'])
    source = files['alphaStochasticCompositeF.glsl']
    util = files['stochasticResolveUtilF.glsl']
    condition = 'if (st_temporal != 0 && st_glow == 0)'
    require(source.count(condition)==1 and source.count('        total = texelFetch(alpha_st_aux, px, 0).g;')==1,
            'review changed temporal composite')
    stored = program(source,util)
    recompute = source.replace(condition,'if (false)')
    direct = program(recompute,util)
    # Separate diagnostic. Supply transmission itself as the scene factor.
    # It bypasses both the aux alpha and cancellation in 1 - rounded alpha.
    factor = recompute.replace('    float total;', '    float total, through;').replace(
        '        total = clamp(1.0 - trans /', '''        through = trans / float(max(st_samples_hw, 1));
        total = clamp(1.0 - trans /''').replace('vec4(colour, total);','vec4(colour, through);')
    require(factor.count('through = trans /')==1 and 'vec4(colour, through);' in factor,
            'review direct transmission diagnostic')
    transmission = program(factor,util)
    enable(0x809D)  # MULTISAMPLE
    bind(FB,seed_fb)
    samples = I()
    fn('glGetIntegerv',None,U,P)(0x80A9,C.byref(samples))
    require(samples.value==8,'expected eight samples')
    use(seed)
    draw(4,0,3)
    bind(FB,current_fb)
    for i,t in enumerate(inputs.values()):
        if t not in (history,aux,mask):
            texture(i,t)
    use(current)
    draw(4,0,3)
    bind(FB,probe_fb)
    for i,t in enumerate(inputs.values()):
        texture(i,t)
    # LLPipeline::compositeAlphaStochastic, colour pass only.
    fn('glBlendEquation',None,U)(0x8006)
    blend = fn('glBlendFuncSeparate',None,U,U,U,U)
    def composite(prog, sky=None, target=scene_fb):
        bind(FB,probe_fb if sky is None else target)
        if sky is None:
            disable(BLEND)
            # The fully transparent endpoint discards. Initialize its
            # neutral factor explicitly, never depend on unallocated data.
            clear(0x1800,0,(F*4)(0,0,0,int(prog==transmission)))
        else:
            enable(BLEND)
            dest = 0x0302 if prog==transmission else 0x0303  # SRC_ALPHA vs ONE_MINUS_SRC_ALPHA
            blend(1,dest,0,dest)
            clear(0x1800,0,(F*4)(sky,sky,sky,1))
        use(prog)
        draw(4,0,3)
        result = np.empty((H,W,4),'f4')
        read(0,0,W,H,0x1908,0x1406,result.ctypes.data)
        require(not ctx['gl'].glGetError() and np.isfinite(result).all(),'invalid GPU readback')
        return result.reshape(4,-1,4)[:,:LEVELS].reshape(-1,4)

    a,b = composite(stored),composite(direct)
    require(np.array_equal(a[:,:3],b[:,:3]),'source colour differs')
    # Include subnormal input values and direct FP32 reference totals.
    through = np.arange(LEVELS,dtype='u2').view('f2').astype('f4')
    means = []
    for n in LANES:
        total = np.zeros_like(through)
        for _ in range(n):
            total += through
        means.append(total/8)
    means = np.concatenate(means)
    require(np.array_equal(1-means,b[:,3]),'direct eight-sample alpha mismatch')
    c = composite(transmission)
    require(np.array_equal(c[:,:3],b[:,:3]) and np.array_equal(c[:,3],means),
            'unexpected transmission control')
    # Do not assume GL render-target conversion rounds to nearest.
    nearest = b[:,3].astype('f2')
    lower = np.where(nearest > b[:,3], np.nextafter(nearest,np.float16(0)), nearest)
    upper = np.where(nearest < b[:,3], np.nextafter(nearest,np.float16(1)), nearest)
    require(np.all((a[:,3]==lower)|(a[:,3]==upper)), 'auxiliary alpha not adjacent to reference')
    require(np.array_equal(composite(stored,64),composite(stored,64)), 'unstable repeat')
    control = composite(stored,64,probe_fb)-composite(direct,64,probe_fb)
    require(np.any(control[:,0]),'higher precision positive control was not sensitive')
    rows = []
    examples = []
    for sky in (1,3.125,4,16,37.5,64,256,1024,4096,65504):
        left,right = composite(stored,sky),composite(direct,sky)
        third = composite(transmission,sky)
        delta = np.abs(left-right)
        near = b[:,3]>=.99
        # The foreground red channel is black. Its exact scene contribution
        # is zero, so this channel isolates the destination blend factor.
        target = means.astype('f8')*sky
        def red_errors(out):
            e = np.abs(out[:,0]-target)
            return dict(max_abs=float(e.max()),near_opaque_max_abs=float(e[near].max()),
                        near_opaque_mean_abs=float(e[near].mean()))
        def summarize(select):
            d = delta[select]
            return dict(pixels=len(d),rgb_changed=int(np.any(d[:,:3],axis=1).sum()),
                        alpha_changed=int((d[:,3]!=0).sum()),maximum_abs_rgb=float(d[:,:3].max()))
        rows.append(dict(sky=sky,all=summarize(slice(None)),near_opaque=summarize(near),
                         red_error=dict(stored=red_errors(left),recomputed=red_errors(right),
                                        transmission_control=red_errors(third))))
        if sky == 64:
            for i in [0,1,0x0400,0x0800,0x0c00,0x1000,0x1400,0x3c00]:
                examples.append(dict(transmission=float(means[i]),ideal_red=float(target[i]),
                                     stored_red=float(left[i,0]),recomputed_red=float(right[i,0]),
                                     transmission_control_red=float(third[i,0])))
    return dict(pixels=len(a),source_alpha_different=int((a[:,3]!=b[:,3]).sum()),
                source_alpha_max_abs=float(np.max(np.abs(a[:,3]-b[:,3]))),
                source_alpha_rounds_down=int((a[:,3]<b[:,3]).sum()),
                source_alpha_rounds_up=int((a[:,3]>b[:,3]).sum()),
                rgba32f_control_sky64_rgb_changed=int(np.any(control[:,:3]!=0,axis=1).sum()),
                uniform_samples_sky64=examples,rows=rows)


def run():
    files = {name:(SHADERS/name).read_text(encoding='utf-8') for name in
             ('alphaStochasticCurrentF.glsl','alphaStochasticCompositeF.glsl','stochasticResolveUtilF.glsl')}
    with patch('sys.argv',[CONTEXT.name]), redirect_stdout(io.StringIO()):
        ctx = runpy.run_path(str(CONTEXT))
    try:
        return dict(spdx='GPL-3.0-or-later',device=ctx['get_string'](0x1F01).decode(),
                    gl=ctx['get_string'](0x1F02).decode(),lanes=LANES,
                    scope='Each lane count applies each nonnegative RG16F red value from zero through one to that many of eight samples. Other samples transmit zero. Current colour feeds temporal history with zero grain. Near opaque means FP32 alpha at least 0.99. No glow pass, tone mapping, reprojection or in-world inference.',
                    comparison='Stored aux.g versus FP32 recomputed total alpha. Identical source RGB. Linear RGBA16F scene, additive RGB ONE and ONE_MINUS_SRC_ALPHA, alpha ZERO and ONE_MINUS_SRC_ALPHA.',
                    controls='RGBA32F scene tests sensitivity at sky 64. The separate transmission control keeps RGBA16F but outputs mean transmission as source alpha and uses SRC_ALPHA for both destination factors. Red errors are relative to exact black over the synthetic sky.',
                    shader_sha256={k:hashlib.sha256(v.encode()).hexdigest() for k,v in files.items()},
                    **experiment(ctx, files))
    finally:
        ctx['gl'].wglMakeCurrent(None,None)
        ctx['gl'].wglDeleteContext(ctx['context'])
        ctx['user'].ReleaseDC(ctx['window'],ctx['hdc'])
        ctx['user'].DestroyWindow(ctx['window'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    result = run()
    text = json.dumps(result,indent=2,allow_nan=False)+'\n'
    if args.record:
        TARGET.write_bytes(text.encode('ascii'))
    print(text,end='')
