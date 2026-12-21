# SPDX-License-Identifier: GPL-3.0-or-later
"""Export sky, cloud and water Slang fragments and their independent GL libraries."""
from pathlib import Path
import re
import tempfile

from shaders.world_helpers import CLASS1, SOURCE, HEADER, _once, _run
from shaders.world_geometry import BLOCK

OUTPUT = CLASS1 / 'slang/air'
UNITS = {
    'windlight/atmosphericsVarsF': 'getSunlitColor getAmblitColor getAdditiveColor getAtmosAttenuation',
    'windlight/atmosphericsHelpersF': 'atmosFragAmbient atmosFragAffectDirectionalLight scaleDownLightFrag',
    'windlight/gammaF': ('scaleSoftClipFrag scaleSoftClipFragLinear scaleSoftClip fullbrightScaleSoftClipFrag '
                         'fullbrightScaleSoftClip'),
    'windlight/atmosphericsF': 'atmosFragLighting atmosFragLightingLinear atmosLighting',
    'environment/waterFogF': ('getWaterFogViewNoClip getWaterFogView applyWaterFogView applyWaterFogViewLinearNoClip '
                              'applyWaterFogViewLinear applySkyAndWaterFog'),
}
STAGES = {'moonF': 'discs', 'sunDiscF': 'discs', 'starsF': 'discs', 'cloudsF': 'cloudSheet',
          'cloudShadowMapF': 'cloudSheet', 'cloudsVolCompositeF': 'history', 'cloudsVolReconF': 'history'}
LOGICAL = {**{k: k.split('/')[-1] for k in UNITS}, **{'deferred/' + k: k for k in STAGES}}
MAPPINGS = {key + '.glsl': 'slang/air/' + name + '.glsl' for key, name in LOGICAL.items()}
SOURCES = {path: 'air/' + STAGES.get(LOGICAL[key[:-5]], 'illumination') + '.slang'
           for key, path in MAPPINGS.items()}
MODULES = set(SOURCES.values()) | {'air/dome.slang'}
FLAGS = {name: (('HAS_EMISSIVE',), ()) for name in ('moonF', 'sunDiscF', 'starsF', 'cloudsF')}
FIELDS = {name: kind for kind, names in {
    'float': 'scene_light_strength sky_hdr_scale waterFogDensity waterFogKS blend_factor custom_alpha '
             'moon_brightness cloud_scale cloud_variance cloud_shadow ctm_altitude_blend',
    'vec2': 'ctm_tc0 ctm_tc_span',
    'vec3': 'moon_dir cloud_pos_density1 cloud_pos_density2 lightnorm',
    'vec4': 'waterPlane waterFogColor ctm_optics cv_sizes cv_frame cv_delta',
    'mat4x4': 'cv_inv_vp cv_prev_vp',
}.items() for name in names.split()}
SAMPLERS = {name: 'sampler2D' for name in ('cloud_noise_texture cloud_noise_texture_next diffuseMap altDiffuseMap '
                                           'depthMap cloud_vol_trace cloud_vol_tdepth cloud_vol_history').split()}
INPUTS = {name: kind for kind, names in {
    'float': 'vary_CloudDensity altitude_blend_factor',
    'vec2': 'vary_texcoord0 vary_texcoord1 vary_texcoord2 vary_texcoord3 screenpos vary_fragcoord',
    'vec3': 'vary_CloudColorSun vary_CloudColorAmbient',
    'vec4': 'vertex_color',
}.items() for name in names.split()}
PORT = re.compile(r'layout\(location = (\d+)\)\s+(in|out) (\w+)\s+((\w+)_\d+);')
SRGB = 'vec3 srgb_to_linear(vec3);'


def _raw(work, module, entry, flags=()):
    dest = work / (entry + ('.vert' if entry.endswith('V') else '.frag'))
    _run('slangc', SOURCE / 'air' / (module + '.slang'), '-entry', entry, '-target', 'glsl', '-profile', 'glsl_460',
         '-no-mangle', '-matrix-layout-row-major', '-line-directive-mode', 'none',
         *('-D' + flag + '=1' for flag in flags), '-o', dest)
    text = dest.read_text(encoding='utf-8')
    prefix = '#version 460\nlayout(column_major) uniform;\nlayout(column_major) buffer;\n'
    if not text.startswith(prefix) or '#extension' in text:
        raise ValueError(f'{entry} needs core GLSL 460 and column-major uniforms')
    return text[len(prefix):]


def _uniforms(text):
    decls = {}
    for block in BLOCK.finditer(text):
        for field in block[3].strip().splitlines():
            kind, name, size = re.fullmatch(r'(\w+)\s+(\w+)_0(\[\d+\])?;', field.strip()).groups()
            if FIELDS.get(name) != kind + (size or ''):
                raise ValueError(f'unknown air field {name}: {kind}')
            reference = f'{block[4]}.{name}_0'
            if reference in text:
                decls[name] = f'uniform {kind} {name}{size or ""};'
                text = text.replace(reference, name)
        text = _once(text, block[0], '')
    for match in re.finditer(r'layout\(binding = \d+\)\s+uniform (\w+) (\w+);', text):
        if SAMPLERS.get(match[2]) != match[1]:
            raise ValueError(f'unexpected sky sampler {match[2]}')
        decls[match[2]] = f'uniform {match[1]} {match[2]};'
        text = _once(text, match[0], '')
    if 'layout(binding' in text or 'uniform block_' in text:
        raise ValueError('incomplete air GL interface')
    return decls, text


def _visible(decls, body):
    return ''.join(line + '\n' for name, line in decls.items() if re.search(r'\b' + name + r'\b', body))


def libraries(work):
    # Split on Slang function definitions, never on a brace in a loop.
    # Reuse the emitted signatures for all external calls between objects.
    uniforms, text = _uniforms(_raw(work, 'illumination', 'checkLighting'))
    globals_ = ('vary_AdditiveColor', 'vary_AtmosAttenuation')
    for name in globals_:
        uniforms[name] = 'in vec3 ' + name + ';'
        text = _once(text, 'vec3 ' + name + ';', '')
    exports = {name for unit in UNITS.values() for name in unit.split()}
    for symbol in exports:
        text = re.sub(r'\b' + symbol + r'_0\(', symbol + '(', text)
    start = text.index('layout(location = 0)')
    defs = {}
    prototypes = {'srgb_to_linear': SRGB}
    for match in re.finditer(r'^(\w+ (\w+)\([^\n]*\))\n\{.*?^\}', text[:start], re.M | re.S):
        defs[match[2]] = match[0]
        prototypes[match[2]] = match[1] + ';'
    if defs.keys() != exports:
        raise ValueError(f'unexpected fragment library exports: {sorted(defs.keys() ^ exports)}')
    files = {}
    for unit, names in UNITS.items():
        local = set(names.split())
        body = '\n\n'.join(body for name, body in defs.items() if name in local)
        external = {k: v for k, v in prototypes.items() if k not in local}
        files[unit] = HEADER + _visible(uniforms, body) + _visible(external, body) + body + '\n'

    # Exercise all five objects through the very same generated caller.
    caller = text[start:]
    for old, varying in zip(('add', 'atten'), globals_):
        # The test entry sets the probe globals from its two inputs. At
        # link time these are already the original service's interpolants.
        port = re.search(r'layout\(location = \d+\)\s+in vec3 (' + old + r'_\d+);', caller)
        caller = _once(caller, port[0], f'in vec3 {varying};')
        caller = _once(caller, f'    {varying} = {port[1]};\n', '')
        caller = re.sub(r'\b' + port[1] + r'\b', varying, caller)
    return files, HEADER + _visible(prototypes, caller) + caller


def check_vertex(work):
    text = _raw(work, 'illumination', 'checkLightingV')
    for match in PORT.finditer(text):
        _, direction, kind, symbol, base = match.groups()
        name = {'add': 'vary_AdditiveColor', 'atten': 'vary_AtmosAttenuation', 'position': 'position'}[base]
        text = _once(text, match[0], f'{direction} {kind} {name};')
        text = re.sub(r'\b' + symbol + r'\b', name, text)
    return HEADER + text


def adapt(work, stage, flags):
    decls, text = _uniforms(_raw(work, STAGES[stage], stage, flags))
    slots = set()
    for match in PORT.finditer(text):
        index, direction, kind, symbol, name = match.groups()
        if direction == 'in' and INPUTS.get(name) == kind:
            text = _once(text, match[0], f'in {kind} {name};')
            text = re.sub(r'\b' + symbol + r'\b', name, text)
        elif direction == 'out' and kind == 'vec4':
            slots.add(int(index))
        else:
            raise ValueError(f'{stage} unexpected air port {symbol}')
    count = (4 if 'HAS_EMISSIVE' in flags else 3) if stage in FLAGS else 1
    if slots != set(range(count)):
        raise ValueError(f'{stage} changed MRT locations')
    return _visible(decls, text) + text.strip() + '\n'


def stage_source(work, name):
    if name not in FLAGS:
        return HEADER + adapt(work, name, ())
    variants = []
    for flags in FLAGS[name]:
        marker = '#if defined(' + flags[0] + ')\n' if flags else '#else\n'
        variants.append(marker + adapt(work, name, flags))
    return HEADER + ''.join(variants) + '#endif\n'


def specialize(text, flags):
    return _once(text, '#version 460\n', '#version 460\n' + ''.join(f'#define {k} 1\n' for k in flags))


def _validate(work, fragments):
    files = []
    for i, stage in enumerate(fragments):
        path = work / f'air{i}.frag'
        path.write_bytes(stage.encode())
        files.append(path)
    for target, options in (('opengl4.5', ['-G']), ('vulkan1.2', [
            '-V', '--target-env', 'vulkan1.2', '-R', '--set-default-uniform-block', 'Air', '0', '8'])):
        binary = work / 'lighting.spv'
        _run('glslangValidator', *options, '--auto-map-locations', '--auto-map-bindings',
             '-Os', '-l', *files, '-o', binary)
        _run('spirv-val', '--target-env', target, binary)


def outputs():
    from shaders import build
    build.compiler_version()
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        units, caller = libraries(work)
        srgb = '#version 460\n' + (CLASS1 / 'environment/srgbF.glsl').read_text(encoding='utf-8')
        _validate(work, [caller, *units.values(), srgb])
        files = {OUTPUT / (LOGICAL[key] + '.glsl'): text for key, text in units.items()}
        for stage in STAGES:
            text = stage_source(work, stage)
            for flags in FLAGS.get(stage, ((),)):
                _validate(work, [specialize(text, flags)])
            files[OUTPUT / (stage + '.glsl')] = text
        return files
