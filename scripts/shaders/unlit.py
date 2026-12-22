# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate glow, fullbright, HUD and the low-class material diagnostics."""
from pathlib import Path
import re
import tempfile

from shaders import lamp_programs as abi
from shaders.user_interface import SOURCE, CLASS1, HEADER, _run


MODULE = 'world/unlit.slang'
MODULES = {MODULE}
OUTPUT = CLASS1 / 'slang/unlit'
STAGES = {'emissiveF': 'emissive', 'pbrglowF': 'glow', 'pbropaqueF': 'hud',
          'fullbrightF': 'fullbright', 'fullbrightShinyF': 'shiny',
          'pbralphaF': 'missingPbr', 'materialF': 'missingBlend'}
MAPPINGS = {('class3' if name == 'fullbrightShinyF' else 'class1') + '/deferred/' + name + '.glsl':
            'slang/unlit/' + name + '.glsl' for name in STAGES}
SOURCES = dict.fromkeys(MAPPINGS.values(), MODULE)
# Ordered from most specific to default, matching the registered permutations.
FLAGS = dict(STOCHASTIC='ALPHA_STOCHASTIC', MASKED='HAS_ALPHA_MASK', HUD='IS_HUD',
             ALPHA='IS_ALPHA', EMISSIVE='HAS_EMISSIVE')
FULLBRIGHT = [('STOCHASTIC', 'ALPHA', 'MASKED'), ('ALPHA', 'MASKED', 'HUD'),
              ('ALPHA', 'MASKED'), ('MASKED', 'HUD'), ('MASKED',), ('HUD',), ()]


def variants(entry):
    if entry == 'missingBlend':
        yield entry, ('BLEND',)
        yield 'missingOpaque', ('EMISSIVE',)
        yield 'missingOpaque', ()
    else:
        for flags in {'fullbright': FULLBRIGHT, 'shiny': [('HUD',), ()]}.get(entry, [()]):
            yield entry, flags


# Only glslang's standalone checks link these declarations to local stubs.
# Viewer programs link against their actual atmosphere, probe and mask libraries.
SERVICES = """
vec3 srgb_to_linear(vec3 c){return c;}
vec3 linear_to_srgb(vec3 c){return c;}
void waterClip(vec3 p){}
void mirrorClip(vec3 p){}
int alpha_stochastic_mask(float a){return int(a);}
void calcAtmosphericVars(vec3 p, vec3 d, float f, out vec3 s, out vec3 a, out vec3 b, out vec3 t){
    s = a = b = t = p;
}
vec4 applySkyAndWaterFog(vec3 p, vec3 b, vec3 t, vec4 c){return c;}
void sampleReflectionProbesLegacy(inout vec3 e, inout vec3 g, inout vec3 l, vec2 u, vec3 p,
    vec3 n, float s, float i, bool t, vec3 a){}
void applyLegacyEnv(inout vec3 c, vec3 l, vec4 s, vec3 p, vec3 n, float i){}
"""


def viewer(glsl, entry):
    version = '#version 460\nlayout(column_major) uniform;\nlayout(column_major) buffer;\n'
    if not glsl.startswith(version):
        raise ValueError(f'Unexpected stage header for {entry}')
    text = glsl[len(version):]
    if abi.BLOCK.search(text):
        text = abi.parameters(text)
    text = re.sub(r'layout\(binding = \d+\)\n(?=uniform sampler2D )', '', text)
    if entry == 'missingOpaque':
        names = ('diffuse', 'specular', 'normal', 'emissionTarget')
        outputs = abi.VARYING.findall(text)
        if len(outputs) not in (3, 4):
            raise ValueError('Incorrect diagnostic buffer count')
        for index, (_, direction, dtype, symbol) in enumerate(outputs):
            if (direction, dtype, symbol) != ('out', 'vec4', names[index] + '_0'):
                raise ValueError('Unexpected diagnostic buffer order')
            text = text.replace(f'layout(location = {index})\nout vec4 {symbol};', '')
            text = re.sub(r'\b' + symbol + r'\b', f'frag_data[{index}]', text)
        return 'out vec4 frag_data[4];\n' + text.lstrip()
    allowed = {'vertex_color', 'vertex_emissive', 'vary_texcoord0', 'vary_texcoord1',
               'vary_position', 'base_color_texcoord', 'emissive_texcoord', 'vary_texture_index'}
    for flat, direction, _, symbol in abi.VARYING.findall(text):
        name = re.sub(r'_\d+$', '', symbol)
        if direction == 'out' and name == 'entryPointParam_' + entry:
            name = 'frag_color'
        elif name not in allowed or bool(flat) != (name == 'vary_texture_index'):
            raise ValueError(f'Unexpected varying {symbol} in {entry}')
        text = re.sub(r'\b' + symbol + r'\b', name, text)
    text = abi.VARYING.sub(r'\1\2 \3 \4;', text)
    if entry in {'glow', 'emissive', 'fullbright'}:
        text = re.sub(r'^in ', 'centroid in ', text, flags=re.MULTILINE)
    if 'layout(' in text or 'entryPointParam' in text or text.count('out vec4 frag_color;') != 1:
        raise ValueError(f'Invalid viewer interface for {entry}')
    return text.rstrip() + '\n'


def generate(work, stage):
    path, binary = work / 'unlit.frag', work / 'unlit.spv'
    body = []
    for entry, flags in variants(stage):
        _run('slangc', SOURCE / MODULE, '-entry', entry, '-target', 'glsl', '-profile', 'glsl_460',
             '-no-mangle', '-matrix-layout-row-major', '-line-directive-mode', 'none',
             *[f'-D{k}={int(k in flags)}' for k in FLAGS], '-o', path)
        glsl = path.read_text(encoding='utf-8')
        path.write_text(glsl + SERVICES, encoding='utf-8')
        _run('glslangValidator', '-V', '--target-env', 'vulkan1.2', path, '-o', binary)
        _run('spirv-val', '--target-env', 'vulkan1.2', binary)
        unit = viewer(glsl, entry)
        if flags:
            condition = ('DIFFUSE_ALPHA_MODE == 1' if flags == ('BLEND',) else
                         ' && '.join(f'defined({FLAGS[k]})' for k in flags))
            body.append(('#elif ' if body else '#if ') + condition + '\n')
        elif body:
            body.append('#else\n')
        body.append(unit)
        path.write_text(HEADER + unit + SERVICES, encoding='utf-8')
        _run('glslangValidator', '-G', '--auto-map-locations', '--auto-map-bindings', path, '-o', binary)
        _run('spirv-val', '--target-env', 'opengl4.5', binary)
    if len(body) > 1:
        body.append('#endif\n')
    return HEADER + ''.join(body)


def outputs():
    with tempfile.TemporaryDirectory() as folder:
        return {OUTPUT / (name + '.glsl'): generate(Path(folder), entry)
                for name, entry in STAGES.items()}
