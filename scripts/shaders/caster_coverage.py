# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile alpha caster entry points and the four linked default-lighting objects."""
from itertools import product
import re
import tempfile
from pathlib import Path

from shaders import lamp_programs as abi
from shaders.user_interface import SOURCE, CLASS1, HEADER, _run


MODULE = 'world/coverage.slang'
MODULES = {MODULE}
OUTPUT = CLASS1 / 'slang/coverage'
STOCHASTIC = 'STOCHASTIC_SHADOW_ALPHA'
FLAGS = (STOCHASTIC, 'IS_FULLBRIGHT')
STAGES = {'shadowF': 'solid', 'avatarShadowF': 'solid', 'treeShadowF': 'tree',
          'pbrShadowAlphaMaskF': 'pbrMask', 'pbrShadowAlphaBlendF': 'pbrBlend',
          'avatarAlphaShadowF': 'avatarBlend', 'avatarAlphaMaskShadowF': 'avatarMask',
          'shadowAlphaMaskF': 'indexedMask', 'lightF': 'light', 'lightNonIndexedF': 'light',
          'lightAlphaMaskF': 'light', 'lightAlphaMaskNonIndexedF': 'light'}
MAPPINGS = {('lighting/' if name.startswith('light') else 'deferred/') + name + '.glsl':
            'slang/coverage/' + name + '.glsl' for name in STAGES}
SOURCES = dict.fromkeys(MAPPINGS.values(), MODULE)


def variants(entry):
    flags = FLAGS if entry == 'indexedMask' else (STOCHASTIC,) if entry in (
        'avatarBlend', 'avatarMask', 'pbrBlend') else ()
    return [dict(zip(flags, selected)) for selected in product((1, 0), repeat=len(flags))]


def viewer(glsl, entry):
    version = '#version 460\nlayout(column_major) uniform;\nlayout(column_major) buffer;\n'
    if not glsl.startswith(version):
        raise ValueError(f'Unexpected stage header for {entry}')
    text = glsl[len(version):]
    if abi.BLOCK.search(text):
        text = abi.parameters(text)
    text = re.sub(r'layout\(binding = \d+\)\n(?=uniform sampler2D )', '', text)
    allowed = {'vary_texcoord0', 'vertex_color', 'target_pos_x', 'post_pos', 'pos_w', 'vary_texture_index'}
    for flat, direction, _, symbol in abi.VARYING.findall(text):
        name = re.sub(r'_\d+$', '', symbol)
        if direction == 'out' and name == 'entryPointParam_' + entry:
            name = 'frag_color'
        elif name not in allowed or bool(flat) != (name == 'vary_texture_index'):
            raise ValueError(f'Unexpected varying {symbol} in {entry}')
        text = re.sub(r'\b' + symbol + r'\b', name, text)
    text = abi.VARYING.sub(r'\1\2 \3 \4;', text)
    if entry == 'light':
        text = text.replace('void main()', 'void default_lighting()')
    if 'layout(' in text or 'entryPointParam' in text or text.count('out vec4 frag_color;') != 1:
        raise ValueError(f'Invalid viewer interface for {entry}')
    return text.rstrip() + '\n'


def generate(work, name, entry):
    indexed = entry == 'indexedMask' or (entry == 'light' and 'NonIndexed' not in name)
    body = []
    for flags in variants(entry):
        defines = {STOCHASTIC: 0, 'IS_FULLBRIGHT': 0, 'INDEXED': int(indexed),
                   'MASK': int('AlphaMask' in name), **flags}
        path, binary = work / (name + '.frag'), work / 'caster.spv'
        _run('slangc', SOURCE / MODULE, '-entry', entry, '-target', 'glsl', '-profile', 'glsl_460',
             '-no-mangle', '-matrix-layout-row-major', '-line-directive-mode', 'none',
             *[f'-D{k}={v}' for k, v in defines.items()], '-o', path)
        glsl = path.read_text(encoding='utf-8')
        # Atmosphere is linked independently in the viewer. Use identity
        # functions only in this offline type and descriptor check.
        services = ('\nvec3 atmosLighting(vec3 c){return c;}\nvec3 scaleSoftClip(vec3 c){return c;}\n'
                    if entry == 'light' else '')
        path.write_text(glsl + services, encoding='utf-8')
        _run('glslangValidator', '-V', '--target-env', 'vulkan1.2', path, '-o', binary)
        _run('spirv-val', '--target-env', 'vulkan1.2', binary)
        unit = viewer(glsl, entry)
        if flags:
            predicate = ' && '.join(f'defined({k})' for k, enabled in flags.items() if enabled)
            body.append((('#elif ' if body else '#if ') + predicate if predicate else '#else') + '\n')
        body.append(unit)
        driver = 'void main(){default_lighting();}\n' if entry == 'light' else ''
        path.write_text(HEADER + unit + services + driver, encoding='utf-8')
        _run('glslangValidator', '-G', '--auto-map-locations', '--auto-map-bindings', path, '-o', binary)
        _run('spirv-val', '--target-env', 'opengl4.5', binary)
    if len(body) > 1:
        body.append('#endif\n')
    return HEADER + ''.join(body)


def outputs():
    with tempfile.TemporaryDirectory() as folder:
        return {OUTPUT / (name + '.glsl'): generate(Path(folder), name, entry)
                for name, entry in STAGES.items()}
