# SPDX-License-Identifier: GPL-3.0-or-later
"""Pair every shadow coverage and linked default-lighting variant on a GL 4.6 surface."""
from renderer_ui_gl import (C, U, I, P, F, fn, program, target, geometry, texture, interface,
                            VERTEX, FRAGMENT, RGBA32F, capture, equal, run, PIXELS)
from shaders import caster_coverage as coverage
from shaders.user_interface import specialize

VERT = """#version 460
out vec4 vertex_color, post_pos;
out float target_pos_x, pos_w;
out vec2 vary_texcoord0;
flat out int vary_texture_index;
uniform int slot;
uniform float tint;
void main() {
    vec2 p = vec2[6](vec2(0,0),vec2(1,0),vec2(1),vec2(0),vec2(1),vec2(0,1))[gl_VertexID];
    gl_Position = vec4(p*2.-1.,0.4*p.x-0.1,1.);
    vertex_color = vec4(.2,1.3,-.05,tint);
    pos_w = 1.0+p.y;
    target_pos_x = 271.5*(p.x-.5);
    post_pos = vec4(gl_Position.xyz, pos_w);
    vary_texcoord0 = p * vec2(.93,1.2);
    vary_texture_index = slot;
}"""
LOOKUP = """
uniform sampler2D tex0, tex1, tex2, tex3;
flat in int vary_texture_index;
vec4 diffuseLookup(vec2 uv) {
    if(vary_texture_index==0) return texture(tex0,uv);
    if(vary_texture_index==1) return texture(tex1,uv);
    if(vary_texture_index==2) return texture(tex2,uv);
    if(vary_texture_index==3) return texture(tex3,uv);
    return vec4(1,0,1,1);
}
"""
LIGHT = """#version 460
vec3 atmosLighting(vec3 v){return v*vec3(.75,.5,1.25);}
vec3 scaleSoftClip(vec3 v){return v-vec3(.01,.02,.03);}
void default_lighting();
void main(){default_lighting();}"""


def compare():
    target(1)
    vao, _ = geometry()
    fn('glBindVertexArray', None, U)(vao)
    fn('glEnable', None, U)(0x0B71)
    for unit in range(4):
        tex = texture(RGBA32F, (128, 128), 81788 + unit)
        fn('glTextureParameteri', None, U, U, I)(tex, 0x2801, 0x2600)
        fn('glTextureParameteri', None, U, U, I)(tex, 0x2800, 0x2600)
        fn('glBindTextureUnit', None, U, U)(unit, tex)
    pairs = 0
    witnesses = set()
    for original, generated in coverage.MAPPINGS.items():
        name = original.split('/')[-1][:-5]
        entry = coverage.STAGES[name]
        base = (coverage.CLASS1 / original).read_text(encoding='utf-8')
        new = (coverage.CLASS1 / generated).read_text(encoding='utf-8')
        for flags in coverage.variants(entry):
            enabled = {k: v for k, v in flags.items() if v}
            old = '#version 460\n' + (LOOKUP if 'diffuseLookup(' in base else '') + base
            stages = [(FRAGMENT, LIGHT)] if entry == 'light' else []
            programs = [program([(VERTEX, VERT), (FRAGMENT, specialize(src, enabled)), *stages])
                        for src in (old, new)]
            assert interface(programs[0]) == interface(programs[1]), (name, flags)
            for case, (cutoff, threshold, tint) in enumerate(
                    ((0., .5, 1.), (.75, .88, .8), (0., .98, .5), (0., .25, .05),
                     (.05, .75, .049), (0., .99, .98))):
                samples = []
                for shader in programs:
                    fn('glUseProgram', None, U)(shader)
                    loc = fn('glGetUniformLocation', I, U, C.c_char_p)
                    for i in range(4):
                        fn('glUniform1i', None, I, I)(loc(shader, f'tex{i}'.encode()), i)
                    fn('glUniform1i', None, I, I)(loc(shader, b'slot'), case-1)
                    for key, value in ((b'minimum_alpha', threshold), (b'tint', tint),
                                       (b'shadow_solid_alpha', .98), (b'shadow_local_alpha_cutoff', cutoff)):
                        fn('glUniform1f', None, I, F)(loc(shader, key), value)
                    fn('glUniform4f', None, I, F, F, F, F)(loc(shader, b'color'), 1., 1., 1., tint)
                    fn('glUniform2f', None, I, F, F)(loc(shader, b'shadow_tile_origin'), 544., 1088.)
                    samples.append(capture(1))
                equal(samples[0][0], samples[1][0], (name, flags, case, 'D24'))
                equal(samples[0][1][0], samples[1][1][0], (name, flags, case, 'RGBA32F'))
                pairs += 1
                if entry in ('avatarBlend', 'indexedMask', 'pbrBlend') and case == 2:
                    witnesses.add(samples[0][0])
            fn('glUseProgram', None, U)(0)
            for shader in programs:
                fn('glDeleteProgram', None, U)(shader)
    assert len(witnesses) >= 4, 'coverage controls were insensitive'
    print(f'PASS {pairs} caster and lighting pairs, {pairs * PIXELS:,} exact depth and colour pixels')


if __name__ == '__main__':
    run(compare)
