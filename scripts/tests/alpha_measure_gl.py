# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare stochastic measurement on Windows OpenGL 4.6 core with NumPy.

Run python -B scripts/tests/alpha_measure_gl.py. Optional --control PATH
also checks the original experiment's proof/generated/alpha_measure.inl.
Both draws sample the same eight lanes. Compare the stored bits before
temporal reconstruction. The viewer's C++ state bridge is outside this test.
"""
import argparse
import ctypes as C
from pathlib import Path
import re
import sys

import numpy as np

if __name__ == '__main__':
    # Leave --opengl to the existing offscreen context helper.
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument('--control', type=Path)
    options, remaining = parser.parse_known_args()
    sys.argv[1:] = remaining

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'perf'))
from slang_gbuffer import (I, P, U, ATTACHMENT, FRAMEBUFFER, VERTEX, FRAGMENT,
                           ROOT, RGBA, D24, NEAREST, fn, program, use, location, run)
from slang_copy import texture, geometry

GENERATED = ROOT.parents[2] / 'llslangmeasure.inl'
RGBA16F, RG16F, R8 = 0x881a, 0x822f, 0x8229
OUTPUTS = (U * 3)(ATTACHMENT, ATTACHMENT + 1, ATTACHMENT + 2)
SIZES = ((1, 1), (3, 5), (64, 32), (173, 59), (257, 129))

# From the M5 AlphaMeasure proof. gl_SampleID forces a separate invocation
# per lane. Pixels 0..14 are exact controls, followed by mixed coverage,
# grain, HDR and invalid input against varying opaque depths.
LANES = """#version 460 core
layout(location=0) out vec4 accum;
layout(location=1) out vec2 throughGlow;
uniform int width;
float nextValue(inout uint x)
{
    x=x*1664525u+1013904223u;
    return float(x>>8u)/16777216.0;
}
void main()
{
    int id=int(gl_FragCoord.x)+width*int(gl_FragCoord.y);
    int s=gl_SampleID;
    float bad=uintBitsToFloat(0x7fc00000u), inf=uintBitsToFloat(0x7f800000u);
    accum=vec4(0);
    throughGlow=vec2(1,0);
    gl_FragDepth=.75;
    switch (id)
    {
    case 0: break;
    case 1: throughGlow.y=s==7 ? .5 : 0; break;
    case 2: throughGlow.x=s==7 ? 0 : 1; break;
    case 3:
        accum=vec4(.25,.5,.75,.5);
        throughGlow.x=.5;
        gl_FragDepth=s==0 ? .25 : s==7 ? .5 : .75;
        break;
    case 4:
        accum=vec4(1);
        accum[s%4]=bad;
        throughGlow=vec2(bad);
        break;
    case 5:
        accum=vec4(inf,-inf,65504,inf);
        throughGlow=vec2(-inf,inf);
        break;
    case 6: if (s==7) accum=vec4(8,4,2,1); break;
    case 7:
        gl_FragDepth=s==0 ? .25 : s==1 ? .5 : .75-4e-6;
        break;
    case 8:
        accum=vec4(float(s%2),0,0,1);
        break;
    case 9:
        accum=vec4(65504,0,1,s<4 ? 9e-6 : 1.1e-5);
        break;
    case 10:
        accum=vec4(-1);
        throughGlow=vec2(inf,-inf);
        break;
    case 11:
        gl_FragDepth=s==0 ? .25 : s==1 ? .5 : .75-2e-5;
        break;
    case 12:
    case 13:
    case 14:
        accum=vec4(.001);
        throughGlow.x=.999;
        if (s==7) gl_FragDepth=id==12 ? 0. : id==13 ? .75-2e-5 : .75-4e-6;
        break;
    default:
        uint r=uint(id)*2654435761u+uint(s)*2246822519u+uint(width);
        float a=nextValue(r);
        float red=nextValue(r), green=nextValue(r), blue=nextValue(r);
        float scale=(id%5==0) ? 64000 : (id%3==0) ? 8 : 1;
        if (s<=id%8)
        {
            accum=vec4(vec3(red,green,blue)*(a*scale),a);
            gl_FragDepth=nextValue(r);
            throughGlow.x=nextValue(r);
            throughGlow.y=id%11==0 ? nextValue(r) : 0;
            if (id%73==0 && s==1) accum.g=bad;
            if (id%89==0 && s==0) throughGlow.x=bad;
        }
    }
}
"""


def fixed_program(fragment):
    shader = program([(VERTEX, '#version 420\n' + (ROOT / 'deferred/postDeferredNoTCV.glsl').read_text()),
                      (FRAGMENT, fragment)])
    assert fn('glGetAttribLocation', I, U, C.c_char_p)(shader, b'position') == 0
    return shader


def measure_program(path):
    source = path.read_text(encoding='utf-8')
    stages = re.findall(r'constexpr char (\w+)\[\] = R"GLSL\((.*?)\)GLSL";', source, re.S)
    assert [name for name, _ in stages] == ['triangle', 'current'], path
    shader = program([(VERTEX, stages[0][1]), (FRAGMENT, stages[1][1])])
    # Don't assign the new samplers. The driver must honor their declared bindings.
    for slot, name in enumerate(('accumulation', 'transmission', 'stochasticDepth', 'opaqueDepth')):
        value = I()
        fn('glGetUniformiv', None, U, I, P)(shader, location(shader, name + '_0'), C.byref(value))
        assert value.value == slot, (name, value.value)
    return shader


def seed(shader, fbo, size):
    width, height = size
    images = (U * 3)()
    fn('glCreateTextures', None, U, I, P)(0x9100, 3, images)  # GL_TEXTURE_2D_MULTISAMPLE
    for image, fmt, slot in zip(images, (RGBA16F, RG16F, D24), (*OUTPUTS[:2], 0x8d00)):
        fn('glTextureStorage2DMultisample', None, U, I, U, I, I, C.c_ubyte)(image, 8, fmt, *size, 1)
        fn('glNamedFramebufferTexture', None, U, U, U, I)(fbo, slot, image, 0)
    fn('glNamedFramebufferDrawBuffers', None, U, I, P)(fbo, 2, OUTPUTS)
    assert fn('glCheckNamedFramebufferStatus', U, U, U)(fbo, FRAMEBUFFER) == 0x8cd5
    use(shader)
    fn('glUniform1i', None, I, I)(location(shader, 'width'), width)
    fn('glEnable', None, U)(0x0b71)  # depth test
    fn('glDepthFunc', None, U)(0x0207)  # always
    fn('glDrawArrays', None, U, I, I)(4, 0, 3)
    fn('glDisable', None, U)(0x0b71)
    fn('glNamedFramebufferTexture', None, U, U, U, I)(fbo, 0x8d00, 0, 0)
    depth = ((np.arange(width * height) * 11939 % 1024) / 1024).astype(np.float32)
    depth[:15] = .75
    scene = texture(D24, size, pixels=depth.ctypes.data)
    for param in (0x2801, 0x2800):
        fn('glTextureParameteri', None, U, U, I)(scene, param, NEAREST)
    return (U * 4)(*images, scene)


def capture(shader, vao, fbo, outputs, pixels, sentinel):
    # Different pre-clears expose incomplete triangles and missing output writes.
    colour = (C.c_float * 4)(*([sentinel] * 4))
    for slot in range(3):
        fn('glClearNamedFramebufferfv', None, U, U, I, P)(fbo, 0x1800, slot, colour)
    fn('glBindVertexArray', None, U)(vao)
    use(shader)
    fn('glDrawArrays', None, U, I, I)(4, 0, 3)
    values = (np.empty((pixels, 4), np.uint16), np.empty((pixels, 4), np.uint16),
              np.empty(pixels, np.uint8))
    for i, out in enumerate(values):
        layout, kind = (0x1903, 0x1401) if i == 2 else (RGBA, 0x140b)  # R8 or half
        fn('glGetTextureImage', None, U, I, U, U, I, P)(
            outputs[i], 0, layout, kind, out.nbytes, out.ctypes.data)
    assert not fn('glGetError', U)(), 'measurement draw or readback'
    return values


def controls(colour, aux, mask):
    assert not colour[0].any() and mask[0] == 0
    assert np.isin(mask, [0, 255]).all()
    for image in (colour, aux):
        assert np.isfinite(image.view(np.float16)).all()
    if len(mask) < 15:
        return
    assert mask[1] == 255 and aux[1, 1] == 0 and not colour[1].any(), 'glow alone'
    assert mask[2] == 255 and aux[2, 1] == 0x3000, 'single opaque lane'
    assert tuple(colour[3]) == (0x3400, 0x3800, 0x3a00, 0x3800)
    assert tuple(aux[3, :3]) == (0, 0x3800, 0x3a00), 'constant colour'
    # D24 cannot represent .5. Allow either adjacent bin only in these
    # analytic controls. The differential still requires exactly equal bits.
    assert aux[3, 3] in (0x37ff, 0x3800)
    assert not colour[4].any() and mask[4] == 0, 'NaN'
    assert tuple(colour[5]) == (0x7bff, 0, 0x7bff, 0x7bff) and aux[5, 1] == 0x3c00, 'infinite HDR'
    assert tuple(colour[6]) == (0x3c00, 0x3800, 0x3400, 0x3000), 'last lane'
    assert aux[7, 3] in (0x37ff, 0x3800) and aux[11, 3] == 0x3400, 'opaque depth threshold'
    assert aux[8, 0] > 0 and mask[8] == 255, 'grain'
    assert not colour[10].any() and mask[10] == 0, 'negative clamp'
    assert not aux[[0, 1, 2, 6, 8], 3].any(), 'no depth winner'
    assert (mask[12:15] == 255).all()
    assert tuple(aux[12:15, 3]) == (0x3c00, 0x3400, 0), 'depth zero, faint winner, opaque tolerance'


def compare(control=None):
    geometry()  # fixed viewer position input
    viewer, empty, fbo = I(), U(), U()
    fn('glGetIntegerv', None, U, P)(0x85b5, C.byref(viewer))
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(empty))
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(fbo))
    fn('glBindFramebuffer', None, U, U)(FRAMEBUFFER, fbo)
    fn('glPixelStorei', None, U, I)(0x0d05, 1)  # tightly packed R8 at odd widths
    fn('glDisable', None, U)(0x0bd0)  # dither
    lanes = fixed_program(LANES)
    fixed = fixed_program('#version 420\n' + (ROOT / 'deferred/alphaStochasticCurrentF.glsl').read_text())
    for name, value in (('alpha_st_accum', 0), ('alpha_st_trans', 1), ('alpha_st_depth', 2),
                        ('depthMap', 3), ('st_samples_hw', 8), ('st_samples', 8)):
        fn('glProgramUniform1i', None, U, I, I)(fixed, location(fixed, name), value)
    programs = {'viewer Slang': measure_program(GENERATED)}
    if control:
        programs['experiment'] = measure_program(control)
    total = 0
    for size in SIZES:
        fn('glViewport', None, I, I, I, I)(0, 0, *size)
        fn('glBindVertexArray', None, U)(viewer.value)
        inputs = seed(lanes, fbo, size)
        outputs = (U * 3)(*(texture(fmt, size) for fmt in (RGBA16F, RGBA16F, R8)))
        for slot, image in zip(OUTPUTS, outputs):
            fn('glNamedFramebufferTexture', None, U, U, U, I)(fbo, slot, image, 0)
        fn('glNamedFramebufferDrawBuffers', None, U, I, P)(fbo, 3, OUTPUTS)
        assert fn('glCheckNamedFramebufferStatus', U, U, U)(fbo, FRAMEBUFFER) == 0x8cd5
        fn('glBindTextures', None, U, I, P)(0, 4, inputs)
        count = size[0] * size[1]
        expected = capture(fixed, viewer.value, fbo, outputs, count, .25)
        controls(*expected)
        for label, shader in programs.items():
            actual = capture(shader, empty, fbo, outputs, count, .875)
            for name, a, b in zip(('colour', 'aux', 'mask'), expected, actual):
                if not np.array_equal(a, b):
                    i = np.nonzero(a != b)[0][0]
                    raise AssertionError(f'{label} {size} {name} pixel {i}: expected {a[i]}, got {b[i]}')
        total += count
        for images in (inputs, outputs):
            fn('glDeleteTextures', None, I, P)(len(images), images)
    use(0)
    for shader in (lanes, fixed, *programs.values()):
        fn('glDeleteProgram', None, U)(shader)
    fn('glDeleteFramebuffers', None, I, P)(1, C.byref(fbo))
    fn('glDeleteVertexArrays', None, I, P)(1, C.byref(empty))
    assert not fn('glGetError', U)()
    print(f'PASS {", ".join(programs)} vs fixed GLSL, {total:,} pixels each over {len(SIZES)} sizes, '
          'eight lanes, both RGBA16F outputs and R8 mask bit-exact')


if __name__ == '__main__':
    run(lambda: compare(options.control))
