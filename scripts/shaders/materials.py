# SPDX-License-Identifier: GPL-3.0-or-later
"""Material fragment layouts and offline adaptation to the viewer's current vertex and draw interfaces."""
from dataclasses import dataclass
from pathlib import Path
import re
import subprocess

from shaders.programs import Stage

CLASS1 = Path(__file__).resolve().parents[2] / 'indra/newview/app_settings/shaders/class1'
TYPES = {'f': 'float', 'f2': 'vec2', 'f3': 'vec3', 'f4': 'vec4', 'i': 'int'}
TARGETS = ('diffuse', 'specular', 'normal', 'emissive')
MAPS = ('diffuseMap', 'bumpMap', 'specularMap', 'emissiveMap')
CLIP = ('0:f4:clipPlane', '16:f:mirror_flag')
SIMPLE_VERTICES = ('avatarEyes', 'diffuse', 'diffuseNoColor', 'bump', 'diffuse', 'diffuse')


@dataclass(frozen=True)
class Layout:
    name: str
    family: str
    targets: int
    vertex: str
    skinned: bool
    varyings: tuple[str, ...]
    fields: tuple[str, ...]
    samplers: tuple[tuple[int, str], ...]
    flags: tuple[str, ...] = ()

    def stage(self):
        params = ','.join(field.rsplit(':', 1)[0] for field in self.fields)
        slots = tuple((index, 'sampler2D') for index, _ in self.samplers)
        return Stage(f'world/{self.family}.slang', self.name, 'frag',
                     tuple(v.split(':')[0] for v in self.varyings), ('f4',) * self.targets,
                     (*slots, (6, f'ubo({params})')), function=self.family + 'Surface',
                     defines=(f'GBUFFER_EMISSIVE={self.targets - 3}', *self.flags))


def layouts(targets):
    pbr = ('f3:vary_position', 'f4:vertex_color', 'f3:vary_normal', 'f3:vary_tangent',
           'flat f:vary_sign', 'f2:base_color_texcoord', 'f2:normal_texcoord', 'f2:metallic_roughness_texcoord')
    params = (*CLIP, '20:f:minimum_alpha', '24:f:metallicFactor', '28:f:roughnessFactor')
    if targets == 4:
        pbr += ('f2:emissive_texcoord',)
        params += ('32:f3:emissiveColor',)
    yield Layout(f'pbr{targets}', 'pbr', targets, 'pbropaque', True, pbr, params, tuple(enumerate(MAPS[:targets])))

    for index in range(16):
        mode = index & 3
        if mode == 1:  # Forward blend and stochastic coverage have a different contract.
            continue
        normal, specular = (index >> 3) & 1, (index >> 2) & 1
        inputs = ('centroid f3:vary_position', 'centroid f4:vertex_color',
                  'centroid f3:vary_normal', 'centroid f2:vary_texcoord0')
        params = ('0:f4:clipPlane', '16:f4:specular_color', '32:f:mirror_flag',
                  '36:f:emissive_brightness', '40:f:env_intensity')
        maps = [(0, MAPS[0])]
        if normal:
            inputs += ('centroid f3:vary_tangent', 'flat f:vary_sign', 'centroid f2:vary_texcoord1')
            maps.append((1, MAPS[1]))
        if specular:
            inputs += ('centroid f2:vary_texcoord2',)
            maps.append((2, MAPS[2]))
        if mode == 2:
            params += ('44:f:minimum_alpha',)
        yield Layout(f'legacy{index}_{targets}', 'legacy', targets, 'material', True, inputs, params, tuple(maps),
                     (f'GBUFFER_MODE={mode}', f'GBUFFER_NORMAL={normal}', f'GBUFFER_SPECULAR={specular}'))

    for index, vertex in enumerate(SIMPLE_VERTICES):
        inputs = ('f2:vary_texcoord0', 'f3:vary_mat0' if index == 3 else 'f3:vary_normal')
        params = CLIP
        maps = [(0, MAPS[0])]
        if index == 2:
            params = ('0:f:minimum_alpha',)
        else:
            inputs += ('f3:vary_position', 'f4:vertex_color')
        if index in (1, 3, 5):
            params += ('20:f:minimum_alpha',)
        if index == 3:
            inputs += ('f3:vary_mat1', 'f3:vary_mat2')
            maps.append((1, MAPS[1]))
        if index in (4, 5):
            inputs += ('flat i:vary_texture_index',)
            maps = [(slot, f'tex{slot}') for slot in range(4)]
        yield Layout(f'simple{index}_{targets}', 'simple', targets, vertex, index >= 3, inputs, params, tuple(maps),
                     (f'GBUFFER_SIMPLE={index}',))


LAYOUTS = tuple(layout for targets in (3, 4) for layout in layouts(targets))


def viewer_source(layout, glsl):
    """Match the current named vertex outputs and loose uniforms once, outside the viewer."""
    samplers = re.findall(r'layout\(binding = (\d+)\)\s+uniform sampler2D (\w+);', glsl)
    if sorted((int(i), var) for i, var in samplers) != list(layout.samplers):
        raise ValueError(f'{layout.name} texture role mismatch')
    block = re.compile(r'layout\(binding = 6\)\s+layout\(std140\) uniform block_\w+\s*\{([^}]+)\}material;')
    fields = [(TYPES[t], name) for _, t, name in (field.split(':') for field in layout.fields)]
    match = block.search(glsl)
    declarations = [f'{kind} {name}_0;' for kind, name in fields]
    if not match or [line.strip() for line in match[1].splitlines() if line.strip()] != declarations:
        raise ValueError(f'{layout.name} material field mismatch')
    loose = '\n'.join(f'uniform {kind} {name};' for kind, name in fields)
    glsl = block.sub(loose, glsl, count=1)
    for _, name in fields:
        glsl = glsl.replace(f'material.{name}_0', name)
    if 'material.' in glsl or 'std140' in glsl:
        raise ValueError(f'{layout.name} contains unmapped material state')

    # Match the entire declaration including interpolation before renaming.
    # Preserve the explicit MRT locations and standardize their linked names.
    for slot, item in enumerate(layout.varyings):
        shape, name = item.split(':')
        prefix, _, kind = shape.rpartition(' ')
        qualifier = prefix + ' ' if prefix else ''
        declaration = f'{qualifier}layout(location = {slot})\nin {TYPES[kind]} {name}_0;'
        if glsl.count('\n' + declaration) != 1:
            raise ValueError(f'{layout.name} missing {item} at {slot}')
        glsl = glsl.replace(declaration, f'{qualifier}in {TYPES[kind]} {name};')
        glsl = re.sub(r'\b' + name + r'_0\b', name, glsl)
    for slot, name in enumerate(TARGETS[:layout.targets]):
        output = f'entryPointParam_{layout.family}Surface_{name}_0'
        if glsl.count(f'layout(location = {slot})\nout vec4 {output};') != 1:
            raise ValueError(f'{layout.name} requires {name} at {slot}')
        glsl = glsl.replace(output, 'gbuffer_' + name)
    if 'entryPointParam_' in glsl or re.search(r'layout\(location = \d+\)\s+in\b', glsl):
        raise ValueError(f'{layout.name} has unmapped inputs or outputs')
    return ('// SPDX-License-Identifier: GPL-3.0-or-later\n'
            '// Generated by scripts/shaders/build.py. Edit the Slang module.\n' + glsl.rstrip() + '\n')


def link(work, layout, source):
    """Link the shipped adapter with the real vertex shader and required helpers."""
    fragment = work / (layout.name + '.viewer.frag')
    fragment.write_bytes(source.encode())
    helpers = []
    flags = ''
    if layout.family == 'pbr':
        helpers.append('deferred/textureUtilV')
    if layout.family == 'legacy':
        if (1, 'bumpMap') in layout.samplers:
            flags += '#define HAS_NORMAL_MAP 1\n'
        if (2, 'specularMap') in layout.samplers:
            flags += '#define HAS_SPECULAR_MAP 1\n'
    if layout.vertex == 'diffuse':
        helpers.append('objects/indexedTextureV' if layout.samplers[0][1] == 'tex0' else 'objects/nonindexedTextureV')
    for skin in range(1 + layout.skinned):
        header = '#version 420\n' + flags
        if skin:
            header += '#define HAS_SKIN 1\n#define MAX_JOINTS_PER_MESH_OBJECT 110\n'
            helpers.append('avatar/objectSkinV')
        paths = []
        for name in [f'deferred/{layout.vertex}V', *helpers]:
            path = work / (name.split('/')[-1] + '.viewer.vert')
            path.write_bytes((header + (CLASS1 / (name + '.glsl')).read_text(encoding='utf-8')).encode())
            paths.append(path)
        subprocess.run(['glslangValidator', '-l', *paths, fragment], check=True,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    return 1 + layout.skinned


def program_table():
    """Both attachment counts use the same material index and vertex path."""
    lines = ['// SPDX-License-Identifier: GPL-3.0-or-later', '// Generated by scripts/shaders/build.py.',
             '#pragma once', 'namespace llgbuffer', '{', 'struct Layout', '{',
             '    const char* fragment;', '    const char* parameters[6];',
             '    unsigned maps;  // diffuse, bump, specular, emissive. Zero selects tex0 through tex3.',
             '};', 'struct Program { Layout base, emissive; };']
    names = ('eyes', 'mask', 'maskNoColor', 'bump', 'indexed', 'indexedMask')
    pairs = list(zip(layouts(3), layouts(4), strict=True))
    for target, group in zip((3, 4), zip(*pairs), strict=True):
        expected = [f'pbr{target}', *(f'legacy{i}_{target}' for i in range(16) if i & 3 != 1),
                    *(f'simple{i}_{target}' for i in range(6))]
        if [layout.name for layout in group] != expected or any(layout.targets != target for layout in group):
            raise ValueError(f'wrong material table for {target} targets')

    def pair(values, indent):
        for layout in values:
            uniforms = ', '.join('"' + field.split(':')[2] + '"' for field in layout.fields)
            mask = 0
            if layout.samplers != tuple((i, f'tex{i}') for i in range(4)):
                for slot, name in layout.samplers:
                    if not 0 <= slot < 4 or name != MAPS[slot] or mask & (1 << slot):
                        raise ValueError(f'unknown or duplicate texture role in {layout.name}')
                    mask |= 1 << slot
                if not mask & 1:
                    raise ValueError(f'missing diffuse map in {layout.name}')
            lines.append(indent + f'{{ "slang/gbuffer/{layout.name}.glsl", {{ {uniforms} }}, {mask}u }},')

    for name, values in zip(('pbr', *names), [pairs[0], *pairs[-6:]], strict=True):
        lines.append(f'inline constexpr Program {name} = {{')
        pair(values, '    ')
        lines.append('};')
    lines.append('inline constexpr Program legacy[] = {')
    entries = iter(pairs[1:-6])
    for index in range(16):
        if index & 3 == 1:
            lines.append('    {}, // Forward blend')
        else:
            values = next(entries)
            if values[0].name != f'legacy{index}_3':
                raise ValueError('legacy shader index mismatch')
            lines.append('    {')
            pair(values, '        ')
            lines.append('    },')
    lines.extend(['};', '}'])
    return '\n'.join(lines) + '\n'
