# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the class-2 alpha surface and expose its existing linked GL interface."""
from pathlib import Path
import re
import tempfile

from shaders.user_interface import BLOCK, CLASS1, HEADER, PORT, SAMPLER, SOURCE, _run


MODULE = 'legacy_alpha/alpha.slang'
MODULES = {MODULE}
ALPHA = SOURCE / MODULE
OUTPUT = CLASS1 / 'slang/legacy_alpha'
MAPPINGS = {'deferred/alphaF.glsl': 'slang/legacy_alpha/alphaF.glsl'}
SOURCES = {'slang/legacy_alpha/alphaF.glsl': MODULE}
# Skinning changes vertex inputs only. The two indexed world surfaces also
# produce coverage, while HUD, impostor and system avatar use sorted alpha.
CASES = (
    ('defined(ALPHA_STOCHASTIC)', ('STOCHASTIC',)),
    # The impostor result discards the shadow value but GL may keep its
    # normals and shadow uniforms active. Preserve the call at link time.
    ('defined(FOR_IMPOSTOR) && defined(HAS_SUN_SHADOW)', ('IMPOSTOR', 'SUN')),
    ('defined(FOR_IMPOSTOR)', ('IMPOSTOR',)),
    ('defined(IS_AVATAR_SKIN) && defined(HAS_SUN_SHADOW)', ('AVATAR', 'SUN')),
    ('defined(IS_AVATAR_SKIN)', ('AVATAR',)),
    ('defined(IS_HUD) && defined(HAS_SUN_SHADOW)', ('HUD', 'SUN')),
    ('defined(IS_HUD)', ('HUD',)),
    ('defined(HAS_SUN_SHADOW)', ('SUN',)),
    ('', ()),
)
FIELDS = {'minimum_alpha': 'float', 'classic_mode': 'int', 'primary_light_dir': 'vec3',
          'light_position[8]': 'vec4', 'light_direction[8]': 'vec3', 'light_attenuation[8]': 'vec4',
          'light_diffuse[8]': 'vec3'}
VARYINGS = {'vary_fragcoord': 'vec3', 'vary_position': 'vec3', 'vary_texcoord0': 'vec2',
            'vary_norm': 'vec3', 'vertex_color': 'vec4', 'vary_texture_index': 'int'}


def adapt(glsl, flags):
    header = '#version 460\nlayout(column_major) uniform;\nlayout(column_major) buffer;\n'
    if not glsl.startswith(header):
        raise ValueError('unexpected legacy alpha version or layout')
    text = glsl[len(header):]
    block, = BLOCK.finditer(text)
    declarations = []
    for field in block[3].strip().splitlines():
        kind, symbol = field.strip().split()
        name, array = re.fullmatch(r'(\w+)_0(\[8\])?;', symbol).groups()
        uniform = name + (array or '')
        if FIELDS.get(uniform) != kind:
            raise ValueError(f'unexpected alpha uniform {kind} {uniform}')
        token = f'{block[4]}.{name}_0'
        if token in text:
            declarations.append(f'uniform {kind} {uniform};')
            text = text.replace(token, name)
    text = text.replace(block[0], '\n'.join(declarations))
    samplers = set()
    for sampler in SAMPLER.finditer(text):
        if sampler[1] != 'sampler2D':
            raise ValueError(f'unexpected alpha sampler {sampler[1]}')
        samplers.add(sampler[2])
        text = text.replace(sampler[0], 'uniform sampler2D ' + sampler[2] + ';')
    expected = {'diffuseMap'} if 'AVATAR' in flags else {'tex0', 'tex1', 'tex2', 'tex3'}
    if samplers != expected:
        raise ValueError(f'alpha sampler mismatch {samplers} instead of {expected}')
    for port in PORT.finditer(text):
        index, direction, kind, symbol, array = port.groups()
        if direction == 'out':
            if kind != 'vec4' or index != '0' or array:
                raise ValueError('unexpected alpha output')
            name = 'frag_color'
            declaration = 'layout(location = 0) out vec4 frag_color;'
        else:
            name = symbol.removesuffix('_0')
            if VARYINGS.get(name) != kind or array:
                raise ValueError(f'unexpected alpha varying {kind} {name}')
            declaration = f'in {kind} {name};'
        text = text.replace(port[0], declaration)
        text = re.sub(r'\b' + symbol + r'\b', name, text)
        qualifier = 'flat' if kind == 'int' else 'centroid'
        if direction == 'in' and qualifier + ' ' + declaration not in text:
            raise ValueError(f'alpha varying lost {qualifier} interpolation')
    for required, enabled in (
        ('waterClip(', 'AVATAR' not in flags),
        ('sampleDirectionalShadow(', 'SUN' in flags),
        ('gl_SampleMask[0]', 'STOCHASTIC' in flags),
        ('alpha_stochastic_mask(', 'STOCHASTIC' in flags),
        ('sampleReflectionProbesLegacy(', not {'IMPOSTOR', 'STOCHASTIC'}.intersection(flags)),
    ):
        if (required in text) != enabled:
            raise ValueError(f'alpha variant {flags} has incorrect {required} contract')
    if any(token in text for token in ('#extension', 'layout(binding', 'uniform block_', 'entryPointParam_')):
        raise ValueError('unmapped alpha surface interface')
    return text.rstrip() + '\n'


def outputs():
    from shaders import build
    build.compiler_version()
    source = ALPHA.read_text(encoding='utf-8')
    notice = re.search(r'/\*\*.*?\*/', source, re.S)
    if not notice or '$/LicenseInfo$' not in notice[0]:
        raise ValueError('missing legacy alpha notice')
    parts = [HEADER, notice[0] + '\n']
    with tempfile.TemporaryDirectory() as temp:
        path = Path(temp) / 'alpha.frag'
        for condition, flags in CASES:
            defines = ['-D' + name + '=' + str(int(name in flags))
                       for name in ('AVATAR', 'SUN', 'STOCHASTIC', 'IMPOSTOR', 'HUD')]
            _run('slangc', ALPHA, '-entry', 'alphaF', '-target', 'glsl', '-profile', 'glsl_460',
                 '-no-mangle', '-matrix-layout-row-major', '-line-directive-mode', 'none',
                 *defines, '-o', path)
            # The atmospheric, shadow and mask ABIs are separate shader objects.
            # The GL test links these, including the motion collector substitutions.
            _run('glslangValidator', path)
            body = adapt(path.read_text(encoding='utf-8'), flags)
            parts.append(('#if ' if condition == CASES[0][0] else '#elif ') + condition + '\n'
                         if condition else '#else\n')
            parts.append(body)
    return {OUTPUT / 'alphaF.glsl': ''.join(parts) + '#endif\n'}
