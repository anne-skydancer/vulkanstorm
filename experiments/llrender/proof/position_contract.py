# SPDX-License-Identifier: GPL-3.0-or-later
"""Check Slang vertex outputs. Use --driver for a Windows GL arithmetic probe."""
import argparse
import ctypes as C
import hashlib
import json
import os
from pathlib import Path
import re
import runpy
import subprocess
import tempfile
from unittest.mock import patch


SOURCE = Path(__file__).resolve().with_suffix('.slang')
REPO = SOURCE.parents[3]
TARGET = SOURCE.parents[1]/'evidence'/'position-contract.json'
INVARIANT = 'invariant gl_Position;\n'
PRECISE = 'precise gl_Position;\n'


def require(condition, detail):
    if not condition:
        raise AssertionError(detail)


def inspect(ir):
    # This fixture has a single output, no dead arithmetic and no branches.
    # Check the result IDs of all four ops and the *same* built-in or block
    # member, not the mere presence of a decoration somewhere in the module.
    positions = re.findall(r'Op(?:Member)?Decorate (%\S+(?: \d+)?) BuiltIn Position\b', ir)
    require(len(positions)==1, 'expected one Position output')
    invariants = re.findall(r'Op(?:Member)?Decorate (%\S+(?: \d+)?) Invariant\b', ir)
    ops = re.findall(r'(%\S+) = OpF(Mul|Add)\b', ir)
    require([op for _,op in ops]==['Mul','Add']*2 and ' Fma ' not in ir, 'unexpected affine ops')
    exact = set(re.findall(r'OpDecorate (%\S+) NoContraction\b', ir))
    mask = ''.join('1' if name in exact else '0' for name,_ in ops)
    return dict(invariant=positions[0] in invariants, no_contraction=mask)


def accepted(result):
    return result['invariant'] and result['no_contraction']=='1111'


def capture(ctx, source):
    """Capture gl_Position before rasterization. No FBO or viewer required."""
    fn,U,I,P = (ctx[k] for k in ('fn','U','I','P'))
    prog = ctx['program']([(0x8B31,source)])
    var = C.c_char_p(b'gl_Position')
    fn('glTransformFeedbackVaryings',None,U,I,P,U)(prog,1,C.byref(var),0x8C8C)
    ctx['link'](prog)
    status = I()
    ctx['program_iv'](prog,0x8B82,C.byref(status))
    require(status.value, 'transform feedback link')
    ctx['use'](prog)
    vao,buf = U(),U()
    fn('glCreateVertexArrays',None,I,P)(1,C.byref(vao))
    fn('glBindVertexArray',None,U)(vao)
    fn('glCreateBuffers',None,I,P)(1,C.byref(buf))
    fn('glNamedBufferStorage',None,U,C.c_ssize_t,P,U)(buf,16,None,0)
    fn('glBindBufferBase',None,U,U,U)(0x8C8E,0,buf)
    # (1+2^-13)*(1-2^-13)-1 is zero after a rounded f32 product,
    # -2^-26 as a fused multiply-add. X tests the first step, Y the last.
    a,b = 1+2**-13,1-2**-13
    inputs = [(a,a,.25,1), (b,1,1,1), (-1,0,0,0), (1,b,1,1), (0,-1,0,0)]
    for i,attr in enumerate(inputs):
        fn('glVertexAttrib4f',None,U,*([C.c_float]*4))(i,*attr)
    fn('glEnable',None,U)(0x8C89)
    fn('glBeginTransformFeedback',None,U)(0)
    fn('glDrawArrays',None,U,I,I)(0,0,1)
    fn('glEndTransformFeedback',None)()
    out = (C.c_float*4)()
    fn('glGetNamedBufferSubData',None,U,C.c_ssize_t,C.c_ssize_t,P)(buf,0,16,out)
    fn('glDeleteBuffers',None,I,P)(1,C.byref(buf))
    fn('glDeleteVertexArrays',None,I,P)(1,C.byref(vao))
    ctx['use'](0)
    fn('glDeleteProgram',None,U)(prog)
    require(ctx['gl'].glGetError()==0 and out[2:]==[.25,1.], 'invalid transform feedback')
    return out[:2]


def study(tmp, ctx):
    env = dict(os.environ, TEMP=str(tmp), TMP=str(tmp), TMPDIR=str(tmp))

    def run(*cmd):
        p = subprocess.run(cmd,cwd=tmp,env=env,capture_output=True,text=True)
        if p.returncode:
            raise RuntimeError(f'{cmd}\n{p.stdout}{p.stderr}')
        return (p.stdout+p.stderr).strip()

    def decode(file, target):
        run('spirv-val','--target-env',target,file)
        return inspect(run('spirv-dis',file))

    def glslang(source, vulkan=False):
        (tmp/'probe.vert').write_text(source,encoding='utf-8',newline='\n')
        flags = ['-V','--target-env','vulkan1.2'] if vulkan else ['-G']
        run('glslangValidator',*flags,'-S','vert','probe.vert','-o','probe.spv')
        return decode('probe.spv','vulkan1.2' if vulkan else 'opengl4.5')

    cases = []
    for entry in ('returned','member','local'):
        for mode in ('default','precise'):
            flags = ['-entry',entry,'-line-directive-mode','none','-fp-mode',mode]
            run('slangc',SOURCE,*flags,'-target','glsl','-profile','glsl_460','-o','raw.vert')
            run('slangc',SOURCE,*flags,'-target','spirv','-profile','spirv_1_5',
                '-emit-spirv-directly','-o','native.spv')
            raw = (tmp/'raw.vert').read_text(encoding='utf-8')
            require(raw.startswith('#version 460\n') and raw.count('gl_Position =')==1, 'GLSL interface')
            require(re.findall(r'location\s*=\s*(\d+)',raw)==list('01234'), 'input locations')
            row = dict(entry=entry,fp_mode=mode,glsl_sha256=hashlib.sha256(raw.encode()).hexdigest(),
                       glsl_precise_locals=len(re.findall(r'\bprecise vec4\b',raw)),
                       glsl_precise_position=bool(re.search(r'\bprecise\s+gl_Position\s*;',raw)),
                       glsl_invariant_position=bool(re.search(r'\binvariant\s+gl_Position\s*;',raw)),
                       glslang_gl=glslang(raw),direct_spirv=decode('native.spv','vulkan1.2'))
            if entry=='local':
                require(row['glslang_gl']['no_contraction']=='1111','precise local lost protection')
            if mode=='precise':
                require(row['direct_spirv']['no_contraction']=='1111','precise SPIR-V mode regressed')
            # Fixture-only declarations. Leave all Slang-generated arithmetic
            # and the gl_Position assignment unmodified.
            def qualified(declarations):
                return raw.replace('#version 460\n','#version 460\n'+declarations,1)
            fixed = qualified(INVARIANT+PRECISE)
            require(accepted(glslang(fixed)) and accepted(glslang(fixed,True)), 'position contract lost')
            if entry=='returned' and mode=='default':
                controls = {k:glslang(qualified(q)) for k,q in
                            [('invariant_only',INVARIANT),('precise_only',PRECISE)]}
                require(not any(map(accepted,controls.values())), 'missing qualifier control accepted')
                combined = glslang(qualified('invariant precise gl_Position;\n'))
            if ctx:
                row['raw_xy'] = capture(ctx,raw)
                if entry=='local':
                    require(row['raw_xy']==[0.,0.],'precise local contracted on driver')
                require(capture(ctx,fixed)==[0.,0.], 'unexpected contraction after qualification')
            cases.append(row)
    result = dict(spdx='GPL-3.0-or-later',source_sha256=hashlib.sha256(SOURCE.read_bytes()).hexdigest(),
                  slang=run('slangc','-version'),glslang=run('glslangValidator','--version').splitlines()[0],
                  spirv_tools=run('spirv-val','--version').splitlines()[0],
                  method='GLSL 460 through glslang -G and direct Slang SPIR-V 1.5. Bits in order are view multiply, view add, clip multiply, clip add.',
                  raw=cases,negative_controls=controls,combined_declaration_glslang_gl=combined,
                  remedy=dict(declarations=[INVARIANT.strip(),PRECISE.strip()],
                              validated_cases=len(cases),glslang_targets=['OpenGL','Vulkan 1.2'],
                              invariant=True,no_contraction='1111'),
                  limits='One two-stage affine fixture. Source requests precise only. Position invariance is a separate requirement. No matrix, cross-pass image, viewer or cross-vendor parity claim.')
    if ctx:
        result['driver'] = dict(device=ctx['get_string'](0x1F01).decode(),gl=ctx['get_string'](0x1F02).decode(),
                                method='Transform feedback X and Y isolate view and clip arithmetic.',
                                fused=-2**-26,separate=0,qualified_xy=[0,0],checked_cases=len(cases))
    return result


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    parser.add_argument('--driver',action='store_true')
    parser.add_argument('--require-raw',action='store_true',help='fail on unqualified Slang output')
    args = parser.parse_args()
    root = REPO/'.fixture-tmp/m01'
    root.mkdir(exist_ok=True,parents=True)
    ctx = None
    if args.driver:
        require(__debug__, 'run driver check without Python -O')
        with patch('sys.argv',['gl_test_context.py']):
            ctx = runpy.run_path(str(REPO/'scripts/perf/gl_test_context.py'))
    try:
        with tempfile.TemporaryDirectory(dir=root) as work:
            report = study(Path(work),ctx)
    finally:
        if ctx:
            ctx['gl'].wglMakeCurrent(None,None)
            ctx['gl'].wglDeleteContext(ctx['context'])
            ctx['user'].ReleaseDC(ctx['window'],ctx['hdc'])
            ctx['user'].DestroyWindow(ctx['window'])
    if args.record:
        TARGET.write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8',newline='\n')
    rejected = [(r['entry'],r['fp_mode'],key) for r in report['raw']
                for key in ('glslang_gl','direct_spirv') if not accepted(r[key])]
    print('Qualified fixture passed. Raw outputs missing at least one guarantee:',len(rejected))
    if args.require_raw:
        require(not rejected,rejected)
