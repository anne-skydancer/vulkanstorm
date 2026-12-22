# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the linked deferred and probe reference matrix on OpenGL 4.6 (Windows or Linux SDL2).

python -B scripts/tests/test_slang_lamps_deferred_gl.py (requires NumPy)
"""
import ctypes as C
from pathlib import Path
import sys


HERE = Path(__file__).resolve().parent
WIDTH, HEIGHT = 97, 63
SIZE = WIDTH, HEIGHT
VERSION = '#version 460\n'
STRUCTS = """
struct GBufferInfo { vec4 albedo; vec4 specular; vec3 normal; vec4 emissive;
                     float gbufferFlag; float envIntensity; };
#define GBUFFER_FLAG_SKIP_ATMOS 0.0
#define GBUFFER_FLAG_HAS_PBR 0.67
#define GBUFFER_FLAG_HAS_HDRI 1.0
#define GET_GBUFFER_FLAG(data, flag) (abs(data-flag)<0.1)
"""
# The synthetic sky is fixed for both sides. Colour space, normals, BRDF,
# reflection probes, AO, depth and the final pass are real viewer shaders.
VERT = VERSION + """
void setAtmosAttenuation(vec3 v) {}
void setAdditiveColor(vec3 v) {}
"""
AIR = VERSION + """
void calcAtmosphericVarsLinear(vec3 p, vec3 n, vec3 l,
                               out vec3 sun, out vec3 ambient, out vec3 atten, out vec3 add)
{
    sun = vec3(.52,.61,.49);
    ambient = vec3(.23,.15,.19) * (1.0 + .1*n.z);
    atten = vec3(1);
    add = vec3(0);
}
"""
DRIVER = VERSION + """
in vec2 vary_fragcoord;
uniform sampler2D sceneMap;
uniform int fixture;
out vec4 result;
vec4 getNorm(vec2);
vec4 getPosition(vec2);
vec4 encodeNormal(vec3, float, float);
void mirrorClip(vec3);
void waterClip(vec3);
float calcAmbientOcclusion(vec4, vec3, vec2);
float calcLegacyDistanceAttenuation(float, float);
float tapScreenSpaceReflection(int, vec2, vec3, vec3, inout vec4, sampler2D, float);
void sampleReflectionProbesWater(inout vec3, inout vec3, vec2, vec3, vec3, float, vec3);
vec4 sampleReflectionProbesDebug(vec3);
void main()
{
    vec2 uv = vary_fragcoord;
    vec4 p = getPosition(uv);
    vec3 n = getNorm(uv).xyz;
    if (fixture == 0)
    {
        float ao = calcAmbientOcclusion(p, n, uv);
        result = vec4(ao, n.xy, 1.);
    }
    else if (fixture == 1)
    {
        vec4 v = vec4(0);
        float hits = tapScreenSpaceReflection(4,uv,vec3((uv-.5)*vec2(2.,1.3),-2.),
                                             normalize(vec3(.8,.3,.44)),v,sceneMap,.94);
        result = vec4(v.rgb, hits);
    }
    else if (fixture == 2)
    {
        vec3 a = vec3(.2,.3,.4), g = vec3(0);
        sampleReflectionProbesWater(a,g,uv,p.xyz,n,.96,vec3(.2,.3,.4));
        result = vec4(a+g,1.);
    }
    else if (fixture == 3)
    {
        result = sampleReflectionProbesDebug(p.xyz);
    }
    else if (fixture == 5)
    {
        float d = uv.x * 2. - .5;
        float f = uv.y * 2. - 1.;
        result = vec4(calcLegacyDistanceAttenuation(d, f), calcLegacyDistanceAttenuation(d, .8),
                      calcLegacyDistanceAttenuation(0., f), calcLegacyDistanceAttenuation(1., f));
    }
    else
    {
        mirrorClip(p.xyz);
        waterClip(p.xyz);
        result = encodeNormal(n,uv.x,uv.y);
    }
}
"""


def compare():
    import numpy as np
    from slang_gbuffer import (I,P,U,S,F,VERTEX,FRAGMENT,RGBA32F,RGBA,FLOAT,ATTACHMENT,FRAMEBUFFER,
                               ROOT,NEAREST,fn,program,use)
    from slang_copy import texture, geometry

    geometry()
    fb,ubo = U(),U()
    fn('glCreateFramebuffers', None, I, P)(1,C.byref(fb))
    fn('glBindFramebuffer', None, U,U)(FRAMEBUFFER,fb)
    fn('glViewport', None, I,I,I,I)(0,0,*SIZE)
    colour = texture(RGBA32F,SIZE)
    fn('glNamedFramebufferTexture', None, U,U,U,I)(fb,ATTACHMENT,colour,0)
    assert fn('glCheckNamedFramebufferStatus',U,U,U)(fb,FRAMEBUFFER) == 0x8cd5
    param = fn('glTextureParameteri', None,U,U,I)
    bind = fn('glBindTextureUnit',None,U,U)
    loc = fn('glGetUniformLocation',I,U,C.c_char_p)
    one = fn('glUniform1f',None,I,F)
    integer = fn('glUniform1i',None,I,I)
    two = fn('glUniform2f',None,I,F,F)
    three = fn('glUniform3f',None,I,F,F,F)
    four = fn('glUniform4f',None,I,F,F,F,F)
    read = fn('glGetTextureImage',None,U,I,I,I,I,P)
    rng = np.random.default_rng(35831)
    names = ('depthMap','normalMap','brdfLut','diffuseRect','specularRect','emissiveRect',
             'lightMap','lightFunc','noiseMap','sceneMap','sceneDepth','diffuseMap')
    for unit,name in enumerate(names):
        pixels = rng.uniform(.015,.92,(HEIGHT,WIDTH,4)).astype('f')
        if name == 'normalMap':
            pixels[...,:2] = .5 + (pixels[...,:2] - .5) * .55
            pixels[...,3] = np.take(np.array([.34,.67,0.,1.]),np.arange(WIDTH) % 4)
        if name == 'specularRect':
            pixels[::4,:,1] = .02
            pixels[::4,:,3] = .96
            pixels[1::4,:,3] = 0.
        if name in ('depthMap','sceneDepth'):
            pixels[...,0] = .25 + pixels[...,0] * .36
        if name == 'noiseMap':
            angle = pixels[...,0] * 6.28
            pixels[...,0] = np.sin(angle)
            pixels[...,1] = np.cos(angle)
        tex = texture(RGBA32F,SIZE,pixels=pixels.ctypes.data)
        param(tex,0x2800,NEAREST)
        param(tex,0x2801,NEAREST)
        bind(unit,tex)

    maps = names + ('environmentMap','reflectionProbes','irradianceProbes','heroProbes')
    for unit,name in enumerate(maps[len(names):],len(names)):
        depth = 6 if name in ('environmentMap','heroProbes') else 24
        handle = U()
        target = 0x8513 if name == 'environmentMap' else 0x9009  # cube, cube array
        fn('glCreateTextures',None,U,I,P)(target,1,C.byref(handle))
        if target == 0x8513:
            fn('glTextureStorage2D',None,U,I,U,I,I)(handle,4,RGBA32F,8,8)
        else:
            fn('glTextureStorage3D',None,U,I,U,I,I,I)(handle,4,RGBA32F,8,8,depth)
        data = rng.uniform(.07,1.3,(depth,8,8,4)).astype('f')
        fn('glTextureSubImage3D',None,U,I,I,I,I,I,I,I,U,U,P)(handle,0,0,0,0,8,8,depth,RGBA,FLOAT,data.ctypes.data)
        fn('glGenerateTextureMipmap',None,U)(handle)
        bind(unit,handle)
    assert not fn('glGetError',U)()

    # Real byte offsets of LLReflectionMapManager::ReflectionProbeData.
    fn('glCreateBuffers',None,I,P)(1,C.byref(ubo))
    block = np.zeros(49248 // 4,dtype='f')
    fn('glNamedBufferStorage',None,U,S,P,U)(ubo,block.nbytes,None,0x0100)
    fn('glBindBufferBase',None,U,U,U)(0x8a11,0,ubo)

    def probes(full, hero):
        block.fill(0.)
        ints = block.view('i4').reshape(-1,4)
        floats = block.reshape(-1,4)
        count = 33 if full else 5
        for i in range(count):
            if i:
                floats[1028+i] = [.13*(i%3),-.2,-1.8,8. if full else 1.6+i*.35]
                floats[1284+i] = [.4+.17*(i%4),.55+.12*(i%4),.0007 if full else .27,0.]
                ints[1541+i] = [i%4,-1,0,1 if full else (0,1,1,-1)[i-1]]
                floats[i*4:i*4+4] = np.diag([1.3,.65,.64,1.])
                floats[i*4+3,:3] = [-.1,.07,1.35]
        floats[1028] = [0.,0.,0.,4096.]
        floats[1284] = [.95,.8,1.,0.]
        ints[1541] = [0,-1,0,0]
        ints[1542,1:3] = [0,count-2]
        ints[1797:].flat[:count-2] = np.arange(2,count)
        ints[2821:3077,0] = 1
        floats[1024:1028] = np.diag([.8,.65,.28,1.])
        floats[1540] = [0.,0.,-1.,2.8]
        ints[3077] = [count,hero,3,1]
        fn('glNamedBufferSubData',None,U,S,S,P)(ubo,0,block.nbytes,block.ctypes.data)

    def draw(label, candidate, features, mode, raw=False):
        detail,level,ssr,hero,emissive,sun,ao,multiply = features
        definitions = STRUCTS + '#define REF_SAMPLE_COUNT 32\n' + f'#define REFMAP_LEVEL {level}\n'
        for switch,active in [('SSR',ssr),('HERO_PROBES',hero),('HAS_EMISSIVE',emissive),
                              ('HAS_SUN_SHADOW',sun),('HAS_SSAO',ao),('SHADOW_NL_MULTIPLY',multiply)]:
            if active:
                definitions += f'#define {switch} 1\n'

        def stage(name, original=None, cls=1, folder='deferred'):
            old = ROOT.parent / f'class{cls}' / folder / ((original or name)+'.glsl')
            new = ROOT / 'slang' / ('post' if name == 'srgbF' else 'gbuffer_light') / (name+'.glsl')
            kind = VERTEX if name.endswith('V') else FRAGMENT
            if candidate:
                source = new.read_text(encoding='utf-8')
                assert source.count(VERSION) == 1
                source = source.replace(VERSION, '')
            else:
                source = old.read_text(encoding='utf-8')
                if name == 'screenSpaceRefl3' and not raw:
                    # If the first step leaves the viewport, the reference's
                    # binary refinement reads delta before any depth sample.
                    # Zero keeps that offscreen ray outside. Report the raw
                    # run too, without relying on an undefined driver value.
                    assert source.count('float delta;') == 1
                    source = source.replace('float delta;', 'float delta = 0.0;')
                if label == 'full' and name == 'reflectionProbe3':
                    # Preserve the reference traversal and its 32-light
                    # budget. Only the additional bounds control needs a
                    # safe slot for the final default cube.
                    array = 'int probeIndex[REF_SAMPLE_COUNT];'
                    assert source.count(array) == 1
                    source = source.replace(array,'int probeIndex[REF_SAMPLE_COUNT + 1];')
            return kind,VERSION + definitions + source

        objects = [stage('globalF'),stage('deferredUtil'),stage('srgbF',folder='environment')]
        objects.append(stage('screenSpaceRefl3' if ssr else 'screenSpaceRefl1',
                             'screenSpaceReflUtil',3 if ssr else 1))
        if label == 'post':
            objects += [stage('screenSpaceReflPostV',cls=3),stage('screenSpaceReflPostF',cls=3)]
        else:
            objects += [stage('softenLightV',cls=2),(VERTEX,VERT),
                        stage('reflectionProbe'+str(detail),'reflectionProbeF',detail)]
            if label == 'soften':
                objects += [stage('gbufferUtil'),stage('softenLightF',cls=3),(FRAGMENT,AIR)]
            else:
                objects += [(FRAGMENT,DRIVER),stage('aoUtil')]
        prog = program(objects)
        use(prog)

        def slot(key):
            return loc(prog,key.encode())

        if detail == 3 and label != 'post':
            index = fn('glGetUniformBlockIndex',U,U,C.c_char_p)(prog,b'ReflectionProbes')
            assert index != 0xffffffff
            size = I()
            fn('glGetActiveUniformBlockiv',None,U,U,U,P)(prog,index,0x8a40,C.byref(size))
            assert size.value == block.nbytes, size.value
        for unit,key in enumerate(maps):
            integer(slot(key),unit)
        two(slot('screen_res'),*SIZE)
        three(slot('primary_light_dir'),.06,.08,.994987)
        four(slot('clipPlane'),.9,.05,.1,.35)
        four(slot('waterPlane'),-.1,.88,.15,.25)
        for key,value in dict(ssao_radius=14.,ssao_max_radius=12.,ssao_factor=.25,ssao_factor_inv=2.,
                              ssao_irradiance_scale=.91,ssao_irradiance_max=.75,sky_hdr_scale=1.3,
                              max_probe_lod=3.,reflection_probe_ambiance=.46,mirror_flag=1.,waterSign=1.,
                              iterationCount=16.,rayStep=.16,distanceBias=.19,depthRejectBias=.1,
                              glossySampleCount=4.,adaptiveStepMultiplier=1.15).items():
            one(slot(key),value)
        for key,diag in [('inv_proj',[1.9,1.35,2.,1.]),('projection_matrix',[.7,.7,.5,1.]),
                         ('inv_modelview_delta',[1.,1.,1.,1.]),('env_mat',[1.,-1.,1.]),
                         ('ssao_effect_mat',[.81,.94,.87])]:
            matrix = np.diag(diag).astype('f')
            if key == 'inv_proj':
                matrix[3,2] = -2.
            if key == 'inv_modelview_delta':
                matrix[3,0] = .018
            fn(f'glUniformMatrix{len(diag)}fv',None,I,I,C.c_ubyte,P)(slot(key),1,0,matrix.ctypes.data)

        samples = []
        for classic,fixture in mode:
            probes(label == 'full',classic)
            integer(slot('fixture'),fixture)
            integer(slot('classic_mode'),classic)
            integer(slot('cube_snapshot'),classic)
            fn('glClearBufferfv',None,U,I,P)(0x1800,0,(F*4)(-1,-1,-1,-1))
            fn('glDrawArrays',None,U,I,I)(4,0,3)
            pixels = np.empty((HEIGHT,WIDTH,4),dtype='f')
            read(colour,0,RGBA,FLOAT,pixels.nbytes,pixels.ctypes.data)
            assert not fn('glGetError',U)() and np.isfinite(pixels).all(), (label,features,fixture)
            if fixture == 1:
                assert np.any(pixels[...,3] > 0) == bool(ssr)
            if fixture == 0:
                assert pixels[...,0].min() < .9 and pixels[...,0].max() == 1.
            if fixture == 5:
                assert pixels[..., 0].min() == 0. and pixels[..., 0].max() == 2.
                assert np.any(pixels[..., 3] == 0.) and np.any(pixels[..., 2] > 1.)
            if fixture == 4:
                assert 0 < (pixels[...,0] < 0.).sum() < WIDTH*HEIGHT
            samples.append(pixels)
        fn('glDeleteProgram',None,U)(prog)
        return np.stack(samples)

    failures = []
    total = 0

    def compare_pair(label,features,modes):
        nonlocal total
        a,b = (draw(label,c,features,modes) for c in (False,True))
        if features[2]:
            raw = draw(label, False, features, modes, raw=True)
            count = np.count_nonzero((raw.view('u4') != b.view('u4')).any(axis=-1))
            print(label, 'raw SSR reference:', count, 'non-identical, peak per channel',
                  np.max(np.abs(raw-b), axis=(0,1,2)), flush=True)
        changed = (a.view('u4') != b.view('u4')).any(axis=-1)
        total += changed.size
        count = np.count_nonzero(changed)
        print(label,''.join(map(str,features)),changed.size,'pixels,',count,
              'non-identical, peak per channel',np.max(np.abs(a-b),axis=(0,1,2)),flush=True)
        if count:
            failures.append((label,features,[int(np.count_nonzero(x)) for x in changed]))

    for ssr in (0,1):
        compare_pair('post',(2,0,ssr,0,0,0,0,0),[(0,-1)])
        compare_pair('controls',(3,1,ssr,1,1,1,1,1),[(0,i) for i in range(6)])
    compare_pair('full',(3,1,0,0,1,1,1,1),[(0,2)])
    for i in range(8):
        x,y,z = i & 1,(i >> 1) & 1,i >> 2
        for detail in (2,3):
            config = (detail,x,y,z if detail == 3 else 0,z,y,x,(x+y+z)%2)
            compare_pair('soften',config,[(0,-1),(1,-1)])
    print('Compared',total,'pixels')
    assert not failures, failures


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('These controls require Python assertions')
    sys.path.insert(0,str(HERE.parent/'perf'))
    from slang_gbuffer import run
    run(compare)
