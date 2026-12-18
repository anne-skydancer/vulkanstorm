# SPDX-License-Identifier: GPL-3.0-or-later
"""Pass-level Firestorm 7.2.5 cutout comparison. No viewer or live scene required."""
import argparse
import ctypes as C
import hashlib
import json
import os
from pathlib import Path
import runpy
import subprocess
import tempfile
from unittest.mock import patch

import numpy as np

from inventory import ORACLE, TAG
from transmission_test import REPO, build
from vectors import check


# Link original named inputs by name and explicit Slang inputs by location.
# Mixing an explicit output location with an implicit input is ambiguous.
VERTEX = """
uniform float ndcZ, baseAlpha, slope, minimum_alpha, mode;
uniform vec2 offset;
SLOT(0) out vec4 vertex_color;
SLOT(1) out vec2 vary_texcoord0;
SLOT(2) flat out vec2 policy;
SLOT(3) out vec4 post_pos;
SLOT(4) out float target_pos_x;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    post_pos = gl_Position = vec4(p*2.-1.,ndcZ,1.);
    target_pos_x = 0.;
    vertex_color = vec4(1.,1.,1.,baseAlpha + slope*p.y);
    vary_texcoord0 = p + offset;
    policy = vec2(minimum_alpha,mode);
}
"""
# The viewer supplies a generated indexed-texture function. This test
# binds one image for the whole draw, so every lookup selects that image.
SINGLE = """uniform sampler2D diffuseMap;
vec4 diffuseLookup(vec2 uv) { return texture(diffuseMap, uv); }
"""
W,H = 256,64
MODES = {'pbr':0,'classic':1,'fullbright':2}
BELOW = float(np.nextafter(np.float32(.88),np.float32(0)))
CASES = [(cut,base,slope,z,filtered) for cut in (0.,.25,.5,.75,.88,.9375,1.)
         for base,slope in ((1.,0.),(.5,0.),(0.,1.),(BELOW,0.),(.88,0.),(.9,0.))
         for z,filtered in ((-.5,False),(.5,True))]
OUTPUT = Path(__file__).resolve().parents[1]/'evidence'/'shadow-mask.json'


def sha(data):
    return hashlib.sha256(data).hexdigest()


def subjects():
    def git(*args):
        return subprocess.check_output(['git',*args],cwd=REPO)
    check(git('rev-parse',TAG+'^{commit}').decode().strip()==ORACLE,'unexpected reference')
    for family in MODES:
        name = 'pbrShadowAlphaMaskF' if family=='pbr' else 'shadowAlphaMaskF'
        path = 'indra/newview/app_settings/shaders/class1/deferred/'+name+'.glsl'
        raw = git('show',ORACLE+':'+path)
        header = '#version 460 core\n'+(SINGLE if family!='pbr' else '')
        if family=='fullbright':
            header += '#define IS_FULLBRIGHT 1\n'
        yield family,path,sha(raw),header+raw.decode('utf-8')


def fixture(ctx):
    fn,u,i,p,f = ctx['fn'],C.c_uint,C.c_int,C.c_void_p,C.c_float
    fb,vao,depth,albedo = u(),u(),u(),u()
    fn('glCreateFramebuffers',None,i,p)(1,C.byref(fb))
    fn('glCreateVertexArrays',None,i,p)(1,C.byref(vao))
    fn('glBindVertexArray',None,u)(vao)
    for tex,fmt in [(depth,0x8CAC),(albedo,0x8058)]: # D32F and RGBA8
        fn('glCreateTextures',None,u,i,p)(0x0DE1,1,C.byref(tex))
        fn('glTextureStorage2D',None,u,i,u,i,i)(tex,1,fmt,W,H)
    fn('glNamedFramebufferTexture',None,u,u,u,i)(fb,0x8D00,depth,0)
    for role in ['Draw','Read']:
        fn('glNamedFramebuffer'+role+'Buffer',None,u,u)(fb,0)
    check(fn('glCheckNamedFramebufferStatus',u,u,u)(fb,0x8D40)==0x8CD5,'depth target')
    fn('glBindFramebuffer',None,u,u)(0x8D40,fb)
    fn('glViewport',None,i,i,i,i)(0,0,W,H)
    fn('glEnable',None,u)(0x0B71)
    fn('glDepthFunc',None,u)(0x0201)
    y,x = np.mgrid[:H,:W]
    image = np.full((H,W,4),255,np.uint8)
    image[:,:,3] = np.where(y%2,x,(x*73+y*19)%256)
    fn('glTextureSubImage2D',None,u,i,i,i,i,i,u,u,p)(albedo,0,0,0,W,H,0x1908,0x1401,image.ctypes.data)
    fn('glBindTextureUnit',None,u,u)(0,albedo)
    param = fn('glTextureParameteri',None,u,u,i)
    location = fn('glGetUniformLocation',i,u,C.c_char_p)
    one = fn('glUniform1f',None,i,f)
    two = fn('glUniform2f',None,i,f,f)
    draw = fn('glDrawArrays',None,u,i,i)
    clear = fn('glClearBufferfv',None,u,i,p)
    read = fn('glGetTextureImage',None,u,i,u,u,i,p)

    def series(source,family,*,explicit=False,offset=0.):
        abi = 'layout(location=loc)' if explicit else ''
        vertex = '#version 460 core\n#define SLOT(loc) '+abi+'\n'+VERTEX
        program = ctx['program']([(0x8B31,vertex),(0x8B30,source)])
        ctx['use'](program)
        # Both sampler bindings default to unit zero. Disable mipmapping.
        result = np.empty((len(CASES),H,W),np.float32)
        for out,(cut,base,slope,z,linear) in zip(result,CASES):
            for key in (0x2800,0x2801):
                param(albedo,key,0x2601 if linear else 0x2600)
            for name,value in [(b'mode',MODES[family]),(b'ndcZ',z),(b'baseAlpha',base),(b'slope',slope),
                               (b'minimum_alpha',cut+offset)]:
                one(location(program,name),value)
            two(location(program,b'offset'),.5/W if linear else 0.,.25/H if linear else 0.)
            clear(0x1801,0,C.byref(f(1)))
            draw(4,0,3)
            read(depth,0,0x1902,0x1406,out.nbytes,out.ctypes.data)
        ctx['use'](0)
        fn('glDeleteProgram',None,u)(program)
        check(ctx['gl'].glGetError()==0 and np.isfinite(result).all(),'draw or readback failed')
        return result

    return image,series


def verify(tmp):
    with patch('sys.argv',['gl_test_context.py']):
        ctx = runpy.run_path(str(REPO/'scripts/perf/gl_test_context.py'))
    image,series = fixture(ctx)
    record = dict(spdx='GPL-3.0-or-later',tag=TAG,oracle=ORACLE,
                  device=ctx['get_string'](0x1F01).decode(),gl=ctx['get_string'](0x1F02).decode(),
                  vertex_sha256=sha(VERTEX.encode()),rgba8_sha256=sha(image.tobytes()),
                  cases_sha256=sha(json.dumps(CASES).encode()),cases_per_family=len(CASES),
                  pixels_per_family=W*H*len(CASES),oracle_runs=3,subjects={},
                  scope='Single-texture mask depth only. Synthetic vertex colour, varyings, cutoffs and UVs. No light selection, skinning, shading or transmission.')
    references = {}
    for family,path,digest,source in subjects():
        reference = series(source,family)
        for _ in range(2):
            check(series(source,family).tobytes()==reference.tobytes(),'unstable reference',family)
        check(np.any(reference<1) and np.any(reference==1),'trivial reference')
        references[family] = reference
        record['subjects'][family] = dict(path=path,source_sha256=digest,adapted_sha256=sha(source.encode()),
                                         d32f_sha256=sha(reference.tobytes()),writes=int((reference<1).sum()))
    # Exact coverage and identical depth bytes. Never derive tolerance from the candidate.
    candidate = build(tmp,'shadow_mask.slang','writeMask',[0],'frag')
    record.update(glsl_sha256=sha(candidate.encode()),
                  negative_control='Candidate cutoff increased by 1/255, all other inputs fixed.')
    for family,ref in references.items():
        result = series(candidate,family,explicit=True)
        perturbed = series(candidate,family,explicit=True,offset=1/255)
        wrong = (ref!=result).sum((1,2))
        adverse = int(np.count_nonzero(ref!=perturbed))
        print(family,'different pixels',int(wrong.sum()),'negative control',adverse)
        if wrong.any():
            print([(CASES[j],int(wrong[j])) for j in np.nonzero(wrong)[0][:6]])
        pbr_delta = int(np.count_nonzero(ref!=references['pbr']))
        check(family=='pbr' or pbr_delta>0,'classic and PBR controls collapsed')
        record['subjects'][family].update(candidate_sha256=sha(result.tobytes()),
                                         different=int(wrong.sum()),perturbed_different=adverse,
                                         different_from_pbr=pbr_delta)
        check(result.tobytes()==ref.tobytes() and adverse>0,'mask mismatch',family)
    return record


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    scratch = REPO/'.fixture-tmp/m01'
    scratch.mkdir(parents=True,exist_ok=True)
    os.environ['TEMP'] = os.environ['TMP'] = str(scratch)
    with tempfile.TemporaryDirectory(dir=scratch) as work:
        result = verify(Path(work))
    if args.record:
        OUTPUT.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print('PASS',result['glsl_sha256'])
