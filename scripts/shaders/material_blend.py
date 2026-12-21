# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the class-3 blended material fragments, including stochastic opacity."""
from itertools import product
from pathlib import Path
import re
import subprocess
import tempfile

from shaders import lamp_directional, lamp_programs


VIEW = Path(__file__).resolve().parents[2] / 'indra/newview'
SOURCE = VIEW / 'slang'
OUTPUT = VIEW / 'app_settings/shaders/class1/slang/material_blend'
MODULE = 'material_blend/material.slang'
MAPPINGS = {'class3/deferred/materialF.glsl': 'slang/material_blend/materialF.glsl'}
SOURCES = dict.fromkeys(MAPPINGS.values(), MODULE)
MODULES = {MODULE}
INPUT = re.compile(r'(centroid|flat) layout\(location = \d+\)\nin (\w+) (\w+)_0;')
MAPS = ('HAS_NORMAL_MAP', 'HAS_SPECULAR_MAP')


def interface(text, flags):
    """Keep the original named, interpolated ports for both opacity consumers."""
    text = text.removeprefix('#version 460\nlayout(row_major) uniform;\nlayout(row_major) buffer;\n')
    text = lamp_programs.parameters(text)
    types = {'vary_position': 'vec3', 'vary_normal': 'vec3',
             'vary_texcoord0': 'vec2', 'vertex_color': 'vec4'}
    if 'HAS_NORMAL_MAP' in flags:
        types.update(vary_tangent='vec3', vary_sign='float', vary_texcoord1='vec2')
    if 'HAS_SPECULAR_MAP' in flags:
        types.update(vary_texcoord2='vec2')
    actual = INPUT.findall(text)
    if {name: kind for _, kind, name in actual} != types:
        raise ValueError(f'Unexpected blended material interface {actual}')
    for mode, _, name in actual:
        if mode != ('flat' if name == 'vary_sign' else 'centroid'):
            raise ValueError(f'Unexpected interpolation: {mode} {name}')
        text = re.sub(r'\b' + name + r'_0\b', name, text)
    text = re.sub(r'(centroid|flat) layout\(location = \d+\)\nin ', r'\1 in ', text)
    text = text.replace('layout(location = 0)\nout vec4 entryPointParam_materialF_0;',
                        'out vec4 frag_color;')
    text = text.replace('entryPointParam_materialF_0', 'frag_color')
    if any(token in text for token in ('#version', 'layout(', 'ParameterGroup', 'entryPointParam_')):
        raise ValueError(f'Unexpected interface in {flags}')
    if re.findall(r'localLight_0\((\d+),', text) != list('1234567'):
        raise ValueError(f'Missing local material lights in {flags}')
    if 'ALPHA_STOCHASTIC' in flags:
        # Keep names intact for LLStochasticMotion's per-stage preprocessor redirects.
        if (text.count('gl_SampleMask[0] = ') != 2 or text.count('void main()') != 1
                or text.count('alpha_stochastic_mask(') != 2
                or 'if((env_intensity) > 0.0)' not in text):
            raise ValueError('Opacity or motion ABI changed')
        for sampler in ('bumpMap', 'specularMap'):
            if 0 <= text.find(f'texture(({sampler})') < text.index('gl_SampleMask[0]'):
                raise ValueError(f'Unbound optional texture read: {sampler}')
    return text


def outputs():
    module = SOURCE / MODULE
    notices = re.findall(r'/\*.*?\*/', module.read_text(encoding='utf-8'), re.S)
    stages = [lamp_directional.HEADER, *(notice+'\n' for notice in notices if 'Copyright' in notice)]
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / 'material.frag'
        first = True
        # Sun lighting is absent in the opacity-only shader. Prefer that
        # branch regardless of whether the source program has sun shadows.
        for normal, specular in product((True, False), repeat=2):
            maps = tuple(name for name, enabled in zip(MAPS, (normal, specular)) if enabled)
            for option in ('ALPHA_STOCHASTIC', 'HAS_SUN_SHADOW', ''):
                flags = maps + ((option,) if option else ())
                condition = ' && '.join(f'defined({name})' for name in flags)
                if condition:
                    stages.append(('#if ' if first else '#elif ') + condition + '\n')
                else:
                    stages.append('#else\n')
                first = False
                subprocess.run(['slangc', module, '-I', SOURCE, '-entry', 'materialF',
                                *(f'-D{flag}' for flag in flags),
                                '-target', 'glsl', '-profile', 'glsl_460', '-no-mangle',
                                '-line-directive-mode', 'none', '-o', path], check=True)
                body = interface(path.read_text(encoding='utf-8'), flags)
                path.write_bytes(('#version 460 core\n' + body).encode())
                subprocess.run(['glslangValidator', path], check=True)
                stages.append(body.strip() + '\n')
    stages.append('#endif\n')
    return {OUTPUT / 'materialF.glsl': ''.join(stages)}
