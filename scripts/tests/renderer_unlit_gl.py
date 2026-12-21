# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the viewer's fullbright, glow, HUD and material diagnostic fragments."""
from renderer_ui_gl import (C, U, I, F, fn, program, target, geometry, texture, interface,
                            VERTEX, FRAGMENT, RGBA32F, FRAMEBUFFER, capture, equal, run, PIXELS, SHAPE)
from renderer_caster_gl import LOOKUP
from renderer_post_gl import image, framebuffer, RGBA16F
from shaders import unlit
from shaders.user_interface import specialize


VERT = """#version 460
out vec4 vertex_color, vertex_emissive, motionPrevious;
out vec3 vary_position, vary_texcoord1;
out vec2 vary_texcoord0, base_color_texcoord, emissive_texcoord;
flat out int vary_texture_index;
uniform int slot;
uniform float tint;
void main(){
    vec2 p = vec2[6](vec2(0,0),vec2(1,0),vec2(1),vec2(0),vec2(1),vec2(0,1))[gl_VertexID];
    gl_Position = vec4(p*2.-1.,0.4*p.x-0.1,1.);
    motionPrevious = gl_Position;
    vertex_color = vec4(.2,1.3,-.05,tint);
    vertex_emissive = vertex_color;
    vary_texcoord0 = p * vec2(.93,1.2);
    base_color_texcoord = p.yx;
    emissive_texcoord = p * vec2(.68,.77);
    vary_texture_index = slot;
    vary_position = vec3(p,0.3);
    vary_texcoord1 = vec3(p.yx,.5);
}"""
# Deliberately non-identity link partners catch changes to argument order,
# premultiplication, and whether view-space operations leak into HUD rendering.
HELPERS = """#version 460
vec3 srgb_to_linear(vec3 c){return c*vec3(.75,-.5,1.25);}
vec3 linear_to_srgb(vec3 c){return c+vec3(.5,.2,.3);}
void waterClip(vec3 p){if(p.x<.19)discard;}
void mirrorClip(vec3 p){if(p.y>.87)discard;}
int alpha_stochastic_mask(float a){return (1<<int(clamp(a * 4.,0.,4.)))-1;}
void calcAtmosphericVars(vec3 p, vec3 d, float f, out vec3 s, out vec3 a, out vec3 b, out vec3 t){
    s=d; a=p.yzx; b=p.zxy*f; t=p;
}
vec4 applySkyAndWaterFog(vec3 p, vec3 b, vec3 t, vec4 c){return vec4(c.rgb*t+b,c.a);}
void sampleReflectionProbesLegacy(inout vec3 e, inout vec3 g, inout vec3 l, vec2 u, vec3 p,
    vec3 n, float s, float i, bool t, vec3 a){e=p;g=n;l=n*i+a;}
void applyLegacyEnv(inout vec3 c, vec3 l, vec4 s, vec3 p, vec3 n, float i){ c+=l*i; }
"""


def cases():
    for original, generated in unlit.MAPPINGS.items():
        name = original.split('/')[-1][:-5]
        base = (unlit.CLASS1.parent / original).read_text(encoding='utf-8')
        new = (unlit.CLASS1 / generated).read_text(encoding='utf-8')
        indexed = 'diffuseLookup(' in base
        old = '#version 460\n' + ('#define HAS_DIFFUSE_LOOKUP 1\n' + LOOKUP if indexed else '') + base
        for entry, flags in unlit.variants(unlit.STAGES[name]):
            enabled = {unlit.FLAGS[k]: 1 for k in flags if k != 'BLEND'}
            if name == 'materialF':
                enabled['DIFFUSE_ALPHA_MODE'] = int('BLEND' in flags)
            if name == 'pbropaqueF':
                enabled['IS_HUD'] = 1
            targets = (4 if 'EMISSIVE' in flags else 3) if entry == 'missingOpaque' else 1
            yield name, old, new, enabled, targets


READ_MASK = """#version 460
layout(binding=4) uniform sampler2DMS layers;
out vec4 color;
void main(){
    for(int lane=0;lane<4;lane++) color[lane]=texelFetch(layers,ivec2(gl_FragCoord.xy),lane).a;
}"""


def sample_alpha(fbo, single, reader):
    # A single-sample framebuffer ignores gl_SampleMask. Preserve every
    # lane in a separate component, including the sentinel for no write.
    bind = fn('glBindFramebuffer', None, U, U)
    bind(FRAMEBUFFER, fbo)
    fn('glClearBufferfv', None, U, I, C.c_void_p)(0x1800, 0, (F * 4)(0, 0, 0, -2))
    fn('glDrawArrays', None, U, I, I)(4, 0, 6)
    bind(FRAMEBUFFER, single)
    fn('glUseProgram', None, U)(reader)
    return capture(1)[1][0]


def compare():
    vao, _ = geometry()
    fn('glBindVertexArray', None, U)(vao)
    fn('glEnable', None, U)(0x0B71)
    buffers = {n: target(n) for n in (1, 3, 4)}
    multi = image(RGBA16F, lanes=4, size=SHAPE)
    msaa = framebuffer([multi])[0]
    reader = program([(VERTEX, VERT), (FRAGMENT, READ_MASK)])
    fn('glBindTextureUnit', None, U, U)(4, multi)
    for unit in range(4):
        tex = texture(RGBA32F, (128, 128), 81788 + unit)
        for key in (0x2801, 0x2800):
            fn('glTextureParameteri', None, U, U, I)(tex, key, 0x2600)
        fn('glBindTextureUnit', None, U, U)(unit, tex)
    pairs = 0
    witnesses = set()
    counts = set()
    for name, old, new, enabled, targets in cases():
        fn('glBindFramebuffer', None, U, U)(FRAMEBUFFER, buffers[targets][0])
        programs = [program([(VERTEX, VERT), (FRAGMENT, specialize(src, enabled)), (FRAGMENT, HELPERS)])
                    for src in (old, new)]
        assert interface(programs[0]) == interface(programs[1]), (name, enabled)
        if 'ALPHA_STOCHASTIC' in enabled:
            aliases = dict(enabled, main='alpha_motion_surface', alpha_stochastic_mask='alpha_motion_mask')
            motion = (unlit.CLASS1 / 'slang/motion/alphaMotionF.glsl').read_text(encoding='utf-8')
            for src in (old, new):
                linked = program([(VERTEX, VERT), (FRAGMENT, specialize(src, aliases)),
                                  (FRAGMENT, HELPERS), (FRAGMENT, motion)])
                fn('glDeleteProgram', None, U)(linked)
        for case, (threshold, tint) in enumerate(((0., -1.), (0., .86), (.5, .15), (.95, .75),
                                                   (.4, 1.2), (.5, .05))):
            samples, lanes = [], []
            for shader in programs:
                fn('glUseProgram', None, U)(shader)
                loc = fn('glGetUniformLocation', I, U, C.c_char_p)
                for i, key in enumerate((b'tex0', b'tex1', b'tex2', b'tex3')):
                    fn('glUniform1i', None, I, I)(loc(shader, key), i)
                for key, value in ((b'slot', case - 1), (b'diffuseMap', 1), (b'emissiveMap', 3)):
                    fn('glUniform1i', None, I, I)(loc(shader, key), value)
                for key, value in ((b'minimum_alpha', threshold), (b'tint', tint)):
                    fn('glUniform1f', None, I, F)(loc(shader, key), value)
                fn('glUniform3f', None, I, F, F, F)(loc(shader, b'emissiveColor'), .54, .12, 1.8)
                samples.append(capture(targets))
                if 'ALPHA_STOCHASTIC' in enabled:
                    lanes.append(sample_alpha(msaa, buffers[1][0], reader))
            label = (name, enabled, case)
            if lanes:
                equal(*lanes, (label, 'MSAA'))
                data = memoryview(lanes[0]).cast('f')
                counts.update(sum(x != -2 for x in data[i:i+4]) for i in range(0, len(data), 4))
            equal(samples[0][0], samples[1][0], (label, 'D24'))
            for slot in range(targets):
                equal(samples[0][1][slot], samples[1][1][slot], (label, slot))
            pairs += 1
            if name == 'fullbrightF' and case == 2:
                witnesses.add(samples[0][0])
        fn('glUseProgram', None, U)(0)
        for shader in programs:
            fn('glDeleteProgram', None, U)(shader)
    assert len(witnesses) >= 3, 'mirror, mask and water clip controls were insensitive'
    assert counts == {0, 1, 2, 3, 4}, ('incomplete coverage controls', counts)
    print(f'PASS {pairs} unlit pairs, {pairs * PIXELS:,} exact depth and colour pixels')


if __name__ == '__main__':
    run(compare)
