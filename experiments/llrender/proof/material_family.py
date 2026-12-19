# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare events 57-88 at the sampled material boundary, before lighting."""
import argparse
import csv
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

from inventory import ORACLE, SHADER, TAG
from light_subjects import REPO, SCRATCH
from transmission_test import build
from vectors import check


HERE = Path(__file__).resolve().parent
TARGET = HERE.parent / 'evidence/material-family.json'
W, H = 16, 16
U, I, P, F = C.c_uint, C.c_int, C.c_void_p, C.c_float
TEX, RGBA32F, RGBA, FLOAT = 0xDE1, 0x8814, 0x1908, 0x1406
FBO, COLOUR = 0x8D40, 0x8CE0
ATTR = ('position', 'normal', 'tangent', 'texcoord0', 'texcoord1', 'texcoord2', 'diffuse_color')
SIZES = (3, 3, 4, 2, 2, 2, 4)
EPS = 2**-17


def digest(data):
    return hashlib.sha256(data).hexdigest()


def subjects(tmp):
    def git(*args):
        return subprocess.check_output(['git', *args], cwd=REPO)
    check(git('rev-parse', TAG+'^{commit}').decode().strip() == ORACLE, 'oracle changed')
    hashes = {}

    def read(path):
        data = git('show', ORACLE+':'+path)
        hashes[path] = digest(data)
        return data.decode().replace('\r\n', '\n')

    manager = ' '.join(read('indra/newview/llviewershadermgr.cpp').split())
    for clause in ('has_skin = i & 0x10', 'alpha_mode = i & 0x3', 'has_normal_map = (i & 0x8)',
                   'has_specular_map = (i & 0x4)', 'if (alpha_mode != 0)',
                   'mRiggedVariant = &gDeferredMaterialProgram[i + 0x10]'):
        check(clause in manager, clause)
    selector = ' '.join(read('indra/llprimitive/llmaterial.cpp').split())
    check('ret == DIFFUSE_ALPHA_MODE_BLEND && !is_alpha' in selector, 'implicit blend')
    check('GBUFFER_FLAG_HAS_ATMOS    0.34' in read('indra/llrender/llshadermgr.cpp'), 'atmos')
    exe = tmp / 'selector.exe'
    subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    HERE/'material_family.cpp', '-o', exe], cwd=tmp, check=True)
    records = subprocess.check_output([exe], cwd=tmp, text=True).splitlines()
    with (TARGET.parent/'programs.csv').open(encoding='utf-8') as f:
        events = {int(r['event']): r for r in csv.DictReader(f)}
    check(len(records) == 32, 'program count')

    vertex = read(SHADER+'class1/deferred/materialV.glsl')
    # Explicit fixture attribute locations, texture matrix, view and supplied pose.
    for slot, (name, width) in enumerate(zip(ATTR, SIZES)):
        decl = f'in vec{width} {name};'
        check(decl in vertex, decl)
        vertex = vertex.replace(decl, f'layout(location={slot}) '+decl)
    vertex += '\nmat4 getObjectSkinnedTransform(){return mat4(0,1,0,0,-1,0,0,0,0,0,1,0,0,0,.25,1);}\n'

    def function(text, signature):
        start = text.index(signature)
        return text[start:text.index('\n}', start)+2]+'\n'

    f = read(SHADER+'class3/deferred/materialF.glsl')
    # Extract the original application logic in memory only. Substitute
    # diagnostic MRTs for lighting and a known glare input for its accumulator.
    head = f[f.index('#define DIFFUSE_ALPHA_MODE_NONE'):f.index('uniform float emissive_brightness')]
    head += """
layout(location=0) out vec4 frag_data[4];
in vec3 vary_position;
const float emissive_brightness=.25;
const float GBUFFER_FLAG_HAS_ATMOS=.34;
"""
    head += function(read(SHADER+'class1/environment/srgbF.glsl'), 'vec3 srgb_to_linear(')
    head += function(read(SHADER+'class1/deferred/globalF.glsl'), 'vec4 encodeNormal(')
    head += f[f.index('uniform sampler2D diffuseMap'):f.index('void waterClip()')]
    for unit, name in enumerate(('diffuseMap', 'bumpMap', 'specularMap')):
        decl = 'uniform sampler2D '+name
        head = head.replace(decl, f'layout(binding={unit}) '+decl)
    head = head.replace('uniform float minimum_alpha;', 'const float minimum_alpha=.5;')
    head = head.replace('uniform float env_intensity;', 'const float env_intensity=.875;')
    head = head.replace('uniform vec4 specular_color;', 'const vec4 specular_color=vec4(.8,.5,.75,.625);')
    head += function(f, 'float getEmissive(')
    head += '\nvoid main(){\n'+f[f.index('vec4 diffcol = texture'):f.index('vec3 pos = vary_position;')]
    head += 'float glare=.875;\n'+f[f.index('glare *= 1.0-emissive;'):f.index('float final_scale = 1;', f.index('glare *= 1.0-emissive;'))]
    head += """
    frag_data[0]=vec4(diffcol.rgb,al);
    frag_data[1]=spec;
    frag_data[2]=vec4(norm,env);
"""
    head += f[f.index('#else // mode is not'):f.index('#if defined(HAS_EMISSIVE)')]
    head += '#endif\nfrag_data[3]=vec4(vary_position,gl_FragCoord.z);\n}\n'
    references = []
    for i, record in enumerate(records):
        key, mode, spec, normal, skin, feature, ordered, masked = map(int, record.split())
        event = events[57+i]
        label = ('Skinned ' if i >= 16 else '')+f'Material Shader {i}'
        check(event['label'] == label and event['first_review_owner'] == 'SurfaceMaterial', event)
        check((key, mode, spec, normal, skin, feature, ordered, masked) ==
              (i, i&3, bool(i&4), bool(i&8), bool(i&16), bool(i&3), i&3 == 1, i&3 == 2), i)
        defines = '#version 460 core\n'+f'#define DIFFUSE_ALPHA_MODE {mode}\n'
        for enabled, flag in zip((spec, normal, skin, feature),
                                 ('SPECULAR_MAP', 'NORMAL_MAP', 'SKIN', 'ALPHA_MASK')):
            if enabled:
                defines += f'#define HAS_{flag} 1\n'
        references.append((defines+vertex, defines+head))
    return references, hashes


def fixture(sign):
    vertices = []
    for x, y in ((-1,-1), (3,-1), (-1,3)):
        u, v = (x+1)/2, (y+1)/2
        vertices.append([x,y,3576.125, 0,0,1, 1,0,0,sign, u,v, 1-u,v, u,1-v, 1,.5,.75,.375])
    y, x = np.mgrid[:H,:W]
    maps = np.empty((3,H,W,4), np.float32)
    maps[0,...,0] = np.array([0,.04044,.04045,.04046,.8,.25,.5,1])[x%8]
    maps[0,...,1] = (y+1)/H
    maps[0,...,2] = .875
    edge = np.float32(.5-1/512)
    maps[0,...,3] = np.array([0, .125, np.nextafter(edge, np.float32(0)), edge,
                              np.nextafter(edge, np.float32(1)), .5, .875, 1])[x%8]
    maps[1] = np.stack([.2+x/32,.1+y/16,np.full_like(x,.9,dtype=float),.1+x/32],axis=-1)
    maps[2] = np.stack([x/W,y/H,(x+y)/24,.1+y/10],axis=-1)
    return np.array(vertices,np.float32), maps


def gpu(ctx, references, stages):
    fn = ctx['fn']
    vao, fb = U(), U()
    fn('glCreateVertexArrays',None,I,P)(1,C.byref(vao))
    fn('glBindVertexArray',None,U)(vao)
    fn('glCreateFramebuffers',None,I,P)(1,C.byref(fb))
    fn('glBindFramebuffer',None,U,U)(FBO,fb)
    buffers, textures = (U*2)(), (U*7)()
    fn('glCreateBuffers',None,I,P)(2,buffers)
    fn('glCreateTextures',None,U,I,P)(TEX,7,textures)
    for i, tex in enumerate(textures):
        fn('glTextureStorage2D',None,U,I,U,I,I)(tex,1,RGBA32F,W,H)
        if i < 3:
            fn('glBindTextureUnit',None,U,U)(i,tex)
            for key in (0x2800,0x2801):
                fn('glTextureParameteri',None,U,U,I)(tex,key,0x2600)
        else:
            fn('glNamedFramebufferTexture',None,U,U,U,I)(fb,COLOUR+i-3,tex,0)
    fn('glDrawBuffers',None,I,P)(4,(U*4)(*range(COLOUR,COLOUR+4)))
    check(fn('glCheckFramebufferStatus',U,U)(FBO)==0x8CD5, 'MRT')
    fn('glViewport',None,I,I,I,I)(0,0,W,H)
    fn('glBindBuffer',None,U,U)(0x8892,buffers[0])
    offset = 0
    for i, size in enumerate(SIZES):
        fn('glEnableVertexAttribArray',None,U)(i)
        fn('glVertexAttribPointer',None,U,I,U,C.c_ubyte,I,P)(i,size,FLOAT,0,sum(SIZES)*4,offset)
        offset += size*4

    def upload(index, array):
        fn('glNamedBufferData',None,U,C.c_ssize_t,P,U)(buffers[index],array.nbytes,array.ctypes.data,0x88E8)

    def link(pair):
        return ctx['program']([(0x8B31,pair[0]),(0x8B30,pair[1])])

    def draw(program, clear=-8):
        ctx['use'](program)
        if clear is not None:
            fn('glClearColor',None,F,F,F,F)(clear,clear,clear,clear)
            fn('glClear',None,U)(0x4000)
        fn('glDrawArrays',None,U,I,I)(4,0,3)
        out = np.empty((4,H,W,4),np.float32)
        for i, plane in enumerate(out):
            fn('glReadBuffer',None,U)(COLOUR+i)
            fn('glReadPixels',None,I,I,I,I,U,U,P)(0,0,W,H,RGBA,FLOAT,plane.ctypes.data)
        check(ctx['gl'].glGetError()==0 and np.isfinite(out).all(), 'raster result')
        return out

    e = np.eye(4,dtype=np.float32)
    view, projection, texture = e.copy(), e.copy(), e.copy()
    view[2,3] = -3576
    projection[2,2:] = [.5,.25]
    texture[1,1], texture[1,3] = -1, 1
    block = np.vstack(([[0,.5,.875,.25],[.8,.5,.75,.625]],
                       [[0,-1,0,0],[1,0,0,0],[0,0,1,.25]],view[:3],projection,
                       e[:3],texture[:2],[[.875,0,0,0]])).astype(np.float32)
    candidate = link(stages)
    original = [link(pair) for pair in references]
    # Original unrigged vertices take P*MV, while the candidate always
    # projects eye space. Use exact binary fractions for this control.
    for ref in original:
        for name, matrix in ((b'modelview_matrix',view), (b'projection_matrix',projection),
                             (b'modelview_projection_matrix',projection@view),
                             (b'texture_matrix0',texture), (b'normal_matrix',np.eye(3,dtype=np.float32))):
            slot = fn('glGetUniformLocation',I,U,C.c_char_p)(ref,name)
            if slot >= 0:
                setter = f'glProgramUniformMatrix{len(matrix)}fv'
                fn(setter,None,U,I,I,C.c_ubyte,P)(ref,slot,1,1,matrix.ctypes.data)
    sampled, layers = [], {}
    discarded = 0
    for sign in (-1,1):
        vertices, maps = fixture(sign)
        upload(0,vertices)
        for tex, image in zip(textures,maps):
            fn('glTextureSubImage2D',None,U,I,I,I,I,I,U,U,P)(tex,0,0,0,W,H,RGBA,FLOAT,image.ctypes.data)
        for i, ref in enumerate(original):
            block[0,0] = i
            upload(1,block)
            fn('glBindBufferBase',None,U,U,U)(0x8A11,3,buffers[1])
            expected, actual = draw(ref), draw(candidate)
            live = actual[3,...,3] != -8
            check(np.array_equal(live,expected[3,...,3] != -8), 'discard mismatch', i)
            mask = maps[0,...,3] >= .5-1/512 if i&3==2 else np.ones((H,W),bool)
            if i>=16:
                mask = np.rot90(mask,-1)
            check(np.array_equal(live,mask), 'threshold',i,live.sum())
            discarded += int((~live).sum())
            check(np.all(actual[3,...,3][live] == (.71875 if i>=16 else .65625)), 'pose', i)
            error = float(np.max(np.abs(expected-actual)))
            check(error<=EPS,'sample mismatch',i,sign,error,np.unravel_index(np.argmax(abs(expected-actual)),expected.shape))
            sampled.append(error)
            if i&3 == 1:
                layers[i] = expected[0]

    # Prelight RGB and measured alpha are sufficient to test ordering.
    # Prove both orders against independent source-over evaluation.
    fn('glEnablei',None,U,U)(0xBE2,0)
    fn('glBlendFuncSeparatei',None,U,U,U,U,U)(0,0x302,0x303,1,0x303)
    composites, blend_errors = [], []
    for order in ((1,29), (29,1)):
        predicted = np.zeros_like(layers[1])
        for i in order:
            src = layers[i]
            predicted *= 1-src[...,3:4]
            predicted[...,:3] += src[...,:3]*src[...,3:4]
            predicted[...,3] += src[...,3]
        for use_candidate in (False,True):
            for step,i in enumerate(order):
                block[0,0] = i
                upload(1,block)
                out = draw(candidate if use_candidate else original[i], None if step else 0)[0]
            blend_errors.append(float(np.max(np.abs(out-predicted))))
        composites.append(out)
    delta = np.max(np.abs(composites[0]-composites[1]),axis=2)
    changed = int((delta>EPS).sum())
    check(max(blend_errors)<=EPS and changed>0, 'alpha order', blend_errors,changed)
    return dict(device=ctx['get_string'](0x1F01).decode(), gl=ctx['get_string'](0x1F02).decode(),
                discarded_per_path=discarded,
                ordered_control=dict(events=[58,86],additional_draws_per_path=4,
                                     changed_pixels_reversed=changed,max_abs_delta_reversed=float(delta.max()),
                                     max_abs_error_vs_source_over=max(blend_errors)),
                event_max_abs_error=[max(sampled[i::32]) for i in range(32)], max_abs_error=max(sampled))


def run():
    SCRATCH.mkdir(parents=True,exist_ok=True)
    os.environ['TMP'] = os.environ['TEMP'] = str(SCRATCH)
    with tempfile.TemporaryDirectory(dir=SCRATCH) as scratch:
        tmp = Path(scratch)
        reference, hashes = subjects(tmp)
        shader = '../shaders/material_family.slang'
        output = (build(tmp,shader,'materialVertex',[3],'vert'),
                  build(tmp,shader,'materialFragment',[0,1,2,3],'frag'))
        with patch('sys.argv',['gl_test_context.py']):
            ctx = runpy.run_path(str(REPO/'scripts/perf/gl_test_context.py'))
        try:
            result = gpu(ctx,reference,output)
        finally:
            ctx['gl'].wglMakeCurrent(None,None)
            ctx['gl'].wglDeleteContext(ctx['context'])
            ctx['user'].ReleaseDC(ctx['window'],ctx['hdc'])
            ctx['user'].DestroyWindow(ctx['window'])
    return dict(spdx='GPL-3.0-or-later',oracle=TAG,commit=ORACLE,oracle_sha256=hashes,
                glsl460_sha256=[digest(s.encode()) for s in output],spirv_val='vulkan1.2',
                events=[57,88],indices=list(range(32)),implicit_and_explicit_selector_cases=320,
                bits=dict(alpha=3,specular=4,normal=8,rigged=16),
                modes=['opaque','ordered blend','mask','emissive'],cutoff=.5,bias=1/512,
                draws_per_path=64,fragments_per_path=64*W*H,
                tangent_signs=[-1,1],absolute_budget=EPS,**result,
                eye_origin_z=3576,window_depth=[.65625,.71875],
                limits='Cache requests only. RGBA32F synthetic maps, exact binary transforms, '
                'one supplied affine pose. Compares eye and window depth, sampled legacy MRTs, '
                'blend prelight inputs and final alpha with injected glare. Excludes joint decoding, '
                'full lighting, mirror and water clips, production layer sorting and compositing, '
                'arbitrary-tilt position invariance, viewer integration and GPU timing.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--record',action='store_true')
    mode.add_argument('--verify',action='store_true')
    args = parser.parse_args()
    evidence = run()
    if args.record:
        TARGET.write_text(json.dumps(evidence,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    if args.verify:
        check(evidence==json.loads(TARGET.read_bytes()),'material evidence changed')
    print('32 programs passed, maximum absolute error',evidence['max_abs_error'])
