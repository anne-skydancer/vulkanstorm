# SPDX-License-Identifier: GPL-3.0-or-later
"""Build PBR alpha, including stochastic and motion surface links, from Slang."""
from pathlib import Path
import re
import tempfile

from shaders.world_helpers import CLASS1, SOURCE, HEADER, _once, _run
from shaders.world_geometry import BLOCK
from shaders import world_air as air

MODULE = 'pbr_alpha/transparent.slang'
MODULES = {MODULE}
OUTPUT = CLASS1 / 'slang/pbr_alpha'
MAPPINGS = {'class2/deferred/pbralphaF.glsl': 'slang/pbr_alpha/pbralphaF.glsl'}
SOURCES = dict.fromkeys(MAPPINGS.values(), MODULE)
# HUD never invokes the world clip, coverage, or lighting services. Its
# branch must win even if it is linked under unrelated common switches.
FLAGS = tuple(mode + mask for mode in (('IS_HUD',), ('ALPHA_STOCHASTIC',), ('HAS_SUN_SHADOW',), ())
              for mask in (('HAS_ALPHA_MASK',), ()))
ALIASES = '#define main alpha_motion_surface\n#define alpha_stochastic_mask alpha_motion_mask\n'
FIELDS = {
    'minimum_alpha': 'float', 'emissiveColor': 'vec3', 'metallicFactor': 'float', 'roughnessFactor': 'float',
    'classic_mode': 'int', 'primary_light_dir': 'vec3', 'light_position': 'vec4[8]',
    'light_direction': 'vec3[8]', 'light_diffuse': 'vec3[8]', 'light_deferred_attenuation': 'vec2[8]',
    'light_attenuation': 'vec4[8]',
}
SAMPLERS = {'diffuseMap', 'bumpMap', 'emissiveMap', 'specularMap'}
PORTS = {
    'base_color_texcoord': 'vec2', 'emissive_texcoord': 'vec2', 'vertex_color': 'vec4',
    'vary_position': 'vec3', 'vary_fragcoord': 'vec3', 'normal_texcoord': 'vec2',
    'metallic_roughness_texcoord': 'vec2', 'vary_normal': 'vec3', 'vary_tangent': 'vec3', 'vary_sign': 'float',
}
SERVICES = {
    'srgb_to_linear': air.SRGB, 'linear_to_srgb': 'vec3 linear_to_srgb(vec3);',
    'mirrorClip': 'void mirrorClip(vec3);', 'waterClip': 'void waterClip(vec3);',
    'alpha_stochastic_mask': 'int alpha_stochastic_mask(float);',
    'calcAtmosphericVarsLinear': air.SERVICES['calcAtmosphericVarsLinear'],
    'sampleDirectionalShadow': air.SERVICES['sampleDirectionalShadow'],
    'sampleReflectionProbes': 'void sampleReflectionProbes(inout vec3, inout vec3, vec2, vec3, vec3, float, bool, vec3);',
    'calcDiffuseSpecular': air.SERVICES['calcDiffuseSpecular'],
    'pbrBaseLight': ('vec3 pbrBaseLight(vec3, vec3, float, vec3, vec3, float, vec3, vec3, float, vec3, '
                     'vec3, vec3, float, vec3, vec3);'),
    'pbrCalcPointLightOrSpotLight': ('vec3 pbrCalcPointLightOrSpotLight(vec3, vec3, float, float, vec3, vec3, '
                                     'vec3, vec3, vec3, vec3, float, float, float, float);'),
    'applySkyAndWaterFog': 'vec4 applySkyAndWaterFog(vec3, vec3, vec3, vec4);',
}


def adapt(raw, flags):
    # Slang owns all code. The GL viewer supplies default uniforms, sampler
    # names, and name-matched varyings instead of descriptor sets/locations.
    text = _once(raw, '#version 460\nlayout(column_major) uniform;\nlayout(column_major) buffer;\n', '')
    uniforms = {}
    for block in BLOCK.finditer(text):
        for field in block[3].strip().splitlines():
            kind, name, size = re.fullmatch(r'(\w+)\s+(\w+)_0(\[\d+\])?;', field.strip()).groups()
            if FIELDS.get(name) != kind + (size or ''):
                raise ValueError(f'PBR alpha uniform changed: {name}')
            uniforms[name] = f'uniform {kind} {name}{size or ""};'
            text = text.replace(f'{block[4]}.{name}_0', name)
        text = _once(text, block[0], '')
    for m in re.finditer(r'layout\(binding = \d+\)\s+uniform sampler2D (\w+);', text):
        if m[1] not in SAMPLERS:
            raise ValueError(f'PBR alpha sampler changed: {m[1]}')
        text = _once(text, m[0], f'uniform sampler2D {m[1]};')
    inputs = set()
    for m in re.finditer(r'(centroid|flat) layout\(location = \d+\)\s+in (\w+) (\w+)_0;', text):
        mode, kind, name = m.groups()
        if PORTS.get(name) != kind or mode != ('flat' if name == 'vary_sign' else 'centroid'):
            raise ValueError(f'PBR alpha interpolation changed: {name}')
        text = _once(text, m[0], f'{mode} in {kind} {name};')
        text = re.sub(r'\b' + name + r'_0\b', name, text)
        inputs.add(name)
    if 'IS_HUD' in flags:
        expected = {'base_color_texcoord', 'vertex_color', 'emissive_texcoord'}
    elif 'ALPHA_STOCHASTIC' in flags:
        expected = {'base_color_texcoord', 'vertex_color', 'vary_position'}
        if text.count('gl_SampleMask[0]') != 1 or text.count('alpha_stochastic_mask(') != 1:
            raise ValueError('missing PBR alpha sample mask')
    else:
        expected = set(PORTS)
        if 'HAS_SUN_SHADOW' not in flags:
            expected.remove('vary_fragcoord')
        if text.count('pbrCalcPointLightOrSpotLight(') != 7:
            raise ValueError('missing PBR alpha lamps')
    if inputs != expected or text.count('layout(') != 1 or 'layout(location = 0)' not in text:
        raise ValueError(f'unexpected PBR alpha interface {flags}, {inputs ^ expected}')
    if ('IS_HUD' not in flags) != ('waterClip(' in text and 'mirrorClip(' in text):
        raise ValueError('changed PBR alpha world clip')
    return air._visible(SERVICES, text) + air._visible(uniforms, text) + text.strip() + '\n'


def emit(work):
    out = work / 'pbralphaF.frag'
    parts = [HEADER]
    for index, flags in enumerate(FLAGS):
        _run('slangc', SOURCE / MODULE, '-entry', 'pbralphaF', '-target', 'glsl', '-profile', 'glsl_460',
             '-no-mangle', '-matrix-layout-row-major', '-line-directive-mode', 'none',
             *('-D' + key + '=1' for key in flags), '-o', out)
        condition = ' && '.join(f'defined({flag})' for flag in flags)
        parts.append((('#elif ' if index else '#if ') + condition + '\n') if flags else '#else\n')
        parts.append(adapt(out.read_text(encoding='utf-8'), flags))
    return ''.join(parts) + '#endif\n'


def dependencies(flags):
    if 'IS_HUD' in flags:
        return ['environment/srgbF']
    if 'ALPHA_STOCHASTIC' in flags:
        return ['environment/srgbF', 'deferred/globalF', 'deferred/deferredUtil',
                'deferred/stochasticSampleF', 'deferred/alphaStochasticF']
    return air.dependencies('waterF', flags)


def surface(text, flags, motion=False):
    selected = air.specialize(text, flags)
    if motion:
        selected = _once(selected, '#version 460\n', '#version 460\n' + ALIASES)
    return selected


def outputs():
    from shaders import build
    build.compiler_version()
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        text = emit(work)
        for flags in FLAGS:
            refs = [air._linked({}, name) for name in dependencies(flags)]
            air._validate(work, [surface(text, flags), *refs])
            if 'ALPHA_STOCHASTIC' in flags:
                collector = (CLASS1 / 'slang/motion/alphaMotionF.glsl').read_text(encoding='utf-8')
                air._validate(work, [surface(text, flags, True), collector, *refs])
        return {OUTPUT / 'pbralphaF.glsl': text}
