# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the terrain, foliage and native glTF fragments for the GL 4.6 linker."""
from itertools import product
from pathlib import Path
import re
import subprocess
import tempfile

from shaders import lamp_directional, lamp_programs


VIEW = Path(__file__).resolve().parents[2] / 'indra/newview'
SOURCE = VIEW / 'slang'
OUTPUT = VIEW / 'app_settings/shaders/class1/slang/terrain'
STAGES = {
    'treeF': 'basic', 'terrainF': 'basic', 'pbrterrainF': 'pbr',
    'pbrterrainUtilF': 'weights', 'pbrmetallicroughnessF': 'gltf',
}
MAPPINGS = {('gltf/' if module == 'gltf' else 'deferred/') + name + '.glsl':
            f'slang/terrain/{name}.glsl' for name, module in STAGES.items()}
SOURCES = {f'slang/terrain/{name}.glsl': f'terrain/{module}.slang' for name, module in STAGES.items()}
MODULES = set(SOURCES.values()) | {'terrain/surface.slang'}
INTERFACE = ('#version 460 core\n#define GBUFFER_FLAG_HAS_PBR 0.67\n'
             '#define GBUFFER_FLAG_HAS_ATMOS 0.34\n#define TERRAIN_TRIPLANAR_BLEND_FACTOR 4.00\n'
             '#define MAX_UBO_VEC4S 1024\n#define HAS_EMISSIVE 1\n')
VARYING = re.compile(r'(flat |centroid )?layout\(location = \d+\)\nin (\w+) +(\w+)_0(\[\d+\])?;')
TARGET = re.compile(r'layout\(location = (\d+)\)\nout vec4 (entryPointParam_\w+);')


def variants(module):
    if module == 'pbr':
        for detail, planes, paint in product(range(0, -5, -1), (3, 1), (1, 0)):
            flags = [f'DETAIL={detail}']
            if planes == 3:
                flags.append('TRI')
            if paint:
                flags.append('PAINT')
            yield (f'TERRAIN_PBR_DETAIL == {detail} && TERRAIN_PLANAR_TEXTURE_SAMPLE_COUNT == {planes}'
                   f' && TERRAIN_PAINT_TYPE == {paint}'), flags
    elif module == 'gltf':
        # The opacity-only pass precedes the blended beauty shader.
        for flags in (('ALPHA_BLEND', 'ALPHA_STOCHASTIC', 'UNLIT'),
                      ('ALPHA_BLEND', 'ALPHA_STOCHASTIC'), ('ALPHA_BLEND', 'UNLIT'),
                      ('ALPHA_BLEND', 'HAS_SUN_SHADOW'), ('ALPHA_BLEND',), ('UNLIT',), ()):
            yield ' && '.join(f'defined({flag})' for flag in flags), flags
    else:
        yield '', ()


def interface(text, module):
    """Match the viewer's named inputs, shared GLTFMaterials block and MRT locations."""
    if module == 'gltf':
        block, = (m for m in lamp_programs.BLOCK.finditer(text) if m[1] == 'GLTFMaterials')
        if block[2].split() != ['vec4', 'gltf_material_data[1024];']:
            raise ValueError('Native glTF material layout changed')
        text = text.replace(block[0], 'layout(std140) uniform GLTFMaterials\n{\n'
                            '    vec4 gltf_material_data[MAX_UBO_VEC4S];\n};\n')
        text = text.replace('GLTFMaterials.', '')
    if 'SLANG_ParameterGroup_' in text:
        text = lamp_programs.parameters(text)
    text = re.sub(r'layout\(binding = \d+\)\n(?=uniform sampler2D )', '', text)
    text = re.sub(r'\b(detail_[0-3]_(?:base_color|metallic_roughness|normal|emissive))_0\b', r'\1', text)
    symbols = {name + '_0': name for _, _, name, _ in VARYING.findall(text)}
    text = VARYING.sub(r'\1in \2 \3\4;', text)
    targets = TARGET.findall(text)
    if [index for index, _ in targets] == ['0', '1', '2', '3']:
        symbols.update({name: f'frag_data[{index}]' for index, name in targets})
        declaration = 'out vec4 frag_data[4];'
    elif [index for index, _ in targets] == ['0'] and module == 'gltf':
        symbols[targets[0][1]] = 'frag_color'
        declaration = 'out vec4 frag_color;'
    else:
        raise ValueError(f'Unexpected {module} color targets {targets}')
    text = TARGET.sub(lambda m: declaration if m[1] == '0' else '', text)
    text = re.sub(r'\b(?:' + '|'.join(symbols) + r')\b', lambda m: symbols[m[0]], text)
    if module != 'gltf':
        text, count = re.subn(r'^ +frag_data\[3\] = .*;$', r'#ifdef HAS_EMISSIVE\n\g<0>\n#endif',
                              text, flags=re.M)
        if count != 1:
            raise ValueError('Missing optional emissive output')
    return text


def compile_stage(unit, path, entry, module, flags):
    subprocess.run(['slangc', path, '-I', SOURCE, '-entry', entry,
                    *(f'-D{flag}' for flag in flags),
                    '-target', 'glsl', '-profile', 'glsl_460', '-no-mangle',
                    '-line-directive-mode', 'none', '-o', unit], check=True)
    text = unit.read_text(encoding='utf-8')
    text = text.removeprefix('#version 460\nlayout(row_major) uniform;\nlayout(row_major) buffer;\n')
    if module == 'weights':
        text = lamp_programs.library(text, entry, ('get_terrain_mix_weights', 'terrainRamp',
                                                   'terrainPaint', 'terrainThreshold', 'terrainAxes'))
        text = re.sub(r'\b(TerrainMix|weight|type)_0\b', r'\1', text)
    else:
        text = interface(text, module)
    if any(token in text for token in ('#version', 'layout(location', 'layout(binding', 'ParameterGroup')):
        raise ValueError(f'Unexpected interface in {entry} {flags}')
    unit.write_bytes((INTERFACE + text).encode())
    subprocess.run(['glslangValidator', unit], check=True)
    return text.strip() + '\n'


def outputs():
    result = {}
    with tempfile.TemporaryDirectory() as directory:
        for name, module in STAGES.items():
            entry = 'checkTerrain' if module == 'weights' else name
            path = SOURCE / 'terrain' / (module + '.slang')
            unit = Path(directory) / (name + '.frag')
            text = lamp_directional.HEADER
            text += ''.join(notice + '\n' for notice in re.findall(
                r'/\*.*?\*/', path.read_text(encoding='utf-8'), re.S) if 'Copyright' in notice)
            choices = list(variants(module))
            for i, (condition, flags) in enumerate(choices):
                if condition:
                    text += ('#elif ' if i else '#if ') + condition + '\n'
                elif i:
                    text += '#else\n'
                text += compile_stage(unit, path, entry, module, flags)
            if module == 'pbr':
                text += '#else\n#error Unexpected PBR terrain configuration\n'
            if len(choices) > 1:
                text += '#endif\n'
            result[OUTPUT / (name + '.glsl')] = text
    return result
