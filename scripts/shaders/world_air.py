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
          'cloudShadowMapF': 'cloudSheet', 'cloudsVolCompositeF': 'history', 'cloudsVolReconF': 'history',
          'cloudsVolWeatherF': 'weather', 'hazeF': 'water', 'waterHazeF': 'water', 'underWaterF': 'water',
          'waterF': 'water', 'waterFallbackF': 'water', 'cloudsVolTraceF': 'volumeRays',
          'cloudShadowVolF': 'volumeRays', 'skyF': 'sky'}
PATHS = {'waterF': 'class3/environment/waterF', 'waterFallbackF': 'class1/environment/waterF',
         'underWaterF': 'environment/underWaterF'}
LOGICAL = {**{k: k.split('/')[-1] for k in UNITS}, **{PATHS.get(k, 'deferred/' + k): k for k in STAGES}}
VOLUME = 'deferred/cloudsVolFuncsF'
LOGICAL[VOLUME] = 'cloudsVolFuncsF'
MAPPINGS = {key + '.glsl': 'slang/air/' + name + '.glsl' for key, name in LOGICAL.items()}
SOURCES = {path: 'air/' + STAGES.get(LOGICAL[key[:-5]], 'illumination') + '.slang'
           for key, path in MAPPINGS.items()}
SOURCES[MAPPINGS[VOLUME + '.glsl']] = 'air/volume.slang'
MODULES = set(SOURCES.values()) | {'air/dome.slang'}
SKY = ('moonF', 'sunDiscF', 'starsF', 'cloudsF', 'skyF')
FLAGS = {name: (('HAS_EMISSIVE',), ()) for name in SKY}
FLAGS['skyF'] = (('HAS_HDRI', 'HAS_EMISSIVE'), ('HAS_HDRI',), ('HAS_EMISSIVE',), ())
FLAGS['underWaterF'] = (('TRANSPARENT_WATER',), ())
FLAGS['cloudsVolTraceF'] = (('CLOUDS_VOL_STILL',), ())
FLAGS['waterF'] = (('TRANSPARENT_WATER', 'SHORELINE_FADE', 'HAS_SUN_SHADOW'),
                   ('TRANSPARENT_WATER', 'SHORELINE_FADE'), ('TRANSPARENT_WATER', 'HAS_SUN_SHADOW'),
                   ('TRANSPARENT_WATER',), ('HAS_SUN_SHADOW',), ())
FIELDS = {name: kind for kind, names in {
    'float': 'scene_light_strength sky_hdr_scale waterFogDensity waterFogKS blend_factor custom_alpha '
             'moon_brightness cloud_scale cloud_variance cloud_shadow ctm_altitude_blend '
             'refScale blurMultiplier fresnelScale fresnelOffset haze_horizon haze_density '
             'density_multiplier max_y cloud_moon_blend sun_moon_blend moon_halo_weight moisture_level '
             'droplet_radius ice_level hdri_split_screen',
    'vec2': 'ctm_tc0 ctm_tc_span',
    'int': 'above_water classic_mode',
    'vec3': 'moon_dir cloud_pos_density1 cloud_pos_density2 lightnorm primary_light_dir '
            'waterFogColorLinear lightDir specular normScale sunlight_color ambient_color blue_horizon '
            'blue_density glow cloud_color cloud_light_transmittance',
    'vec4': 'waterPlane waterFogColor ctm_optics cv_sizes cv_frame cv_delta '
            'cvw_sky cvw_density1 cvw_density2 cvw_cover cvw_growth cvw_mean '
            'cv_map cv_gain cv_light cvs_map cvs_light night_sky_params',
    'vec3[3]': 'night_sky_axes',
    'mat3x3': 'env_mat',
    'vec4[3]': 'cv_layer cv_shape cv_place cv_noise cv_march',
    'mat4x4': 'cv_inv_vp cv_prev_vp',
}.items() for name in names.split()}
SAMPLERS = {name: 'sampler2D' for name in ('cloud_noise_texture cloud_noise_texture_next diffuseMap altDiffuseMap '
                                           'depthMap cloud_vol_trace cloud_vol_tdepth cloud_vol_history '
                                           'exclusionTex bumpMap bumpMap2 screenTex cloud_vol_weather '
                                           'cloud_vol_curl rainbow_map halo_map night_sky_cells night_sky_stars '
                                           'environmentMap').split()}
SAMPLERS['night_sky_milky_way'] = 'usampler2D'
SAMPLERS['cloud_vol_base'] = 'sampler3D'
SAMPLERS['cloud_vol_erosion'] = 'sampler3D'
INPUTS = {name: kind for kind, names in {
    'float': 'vary_CloudDensity altitude_blend_factor vary_LightNormPosDot vary_MoonNormPosDot',
    'vec2': 'vary_texcoord0 vary_texcoord1 vary_texcoord2 vary_texcoord3 screenpos vary_fragcoord',
    'vec3': 'vary_CloudColorSun vary_CloudColorAmbient vary_position vary_light_dir vary_tangent vary_normal '
            'vary_sky_dir vary_HazeColor vary_rel_pos',
    'vec4': 'vertex_color refCoord littleWave view',
}.items() for name in names.split()}
PORT = re.compile(r'layout\(location = (\d+)\)\s+(in|out) (\w+)\s+((\w+)_\d+);')
SRGB = 'vec3 srgb_to_linear(vec3);'
SERVICES = {
    'cv_trace': 'void cv_trace(vec3, float, bool, out vec3, out float, out float);',
    'cv_to_height': 'float cv_to_height(vec3, vec3, float);',
    'cv_density': 'float cv_density(vec3, int, bool);',
    'linear_to_srgb_unclamped': 'vec3 linear_to_srgb_unclamped(vec3);',
    'srgb_to_linear': SRGB, 'getDepth': 'float getDepth(vec2);', 'getNorm': 'vec4 getNorm(vec2);',
    'getPositionWithDepth': 'vec4 getPositionWithDepth(vec2, float);',
    'getPositionWithNDC': 'vec3 getPositionWithNDC(vec3);',
    'calcAtmosphericVarsLinear': ('void calcAtmosphericVarsLinear(vec3, vec3, vec3, out vec3, out vec3, '
                                  'out vec3, out vec3);'),
    'mirrorClip': 'void mirrorClip(vec3);', 'getWaterFogView': 'vec4 getWaterFogView(vec3);',
    'applyWaterFogViewLinear': 'vec4 applyWaterFogViewLinear(vec3, vec4);',
    'applyWaterFogViewLinearNoClip': 'vec4 applyWaterFogViewLinearNoClip(vec3, vec4);',
    'sampleDirectionalShadow': 'float sampleDirectionalShadow(vec3, vec3, vec2);',
    'sampleReflectionProbesWater': ('void sampleReflectionProbesWater(inout vec3, inout vec3, vec2, vec3, '
                                     'vec3, float, vec3);'),
    'calcDiffuseSpecular': 'void calcDiffuseSpecular(vec3, float, inout vec3, inout vec3);',
    'pbrPunctual': 'void pbrPunctual(vec3, vec3, float, float, vec3, vec3, vec3, out float, out vec3, out vec3);',
}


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


def volume_library(work):
    decls, text = _uniforms(_raw(work, 'volume', 'checkVolume'))
    text = text[:text.index('layout(location = 0)')].strip() + '\n'
    for symbol in ('cv_trace', 'cv_to_height', 'cv_density'):
        if not re.search(r'^(float|void) ' + symbol + r'_0\(', text, re.M):
            raise ValueError(f'cloud volume missing {symbol}')
        text = re.sub(r'\b' + symbol + r'_0\(', symbol + '(', text)
    services = {k: SERVICES[k] for k in ('srgb_to_linear', 'linear_to_srgb_unclamped')}
    return HEADER + _visible(services, text) + _visible(decls, text) + text


def adapt(work, stage, flags):
    decls, text = _uniforms(_raw(work, STAGES[stage], stage, flags))
    slots = set()
    for match in PORT.finditer(text):
        index, direction, kind, symbol, name = match.groups()
        expected = 'vec4' if (stage, name) in (('waterHazeF', 'vary_fragcoord'),
                                               ('skyF', 'vary_position')) else INPUTS.get(name)
        if direction == 'in' and expected == kind:
            text = _once(text, match[0], f'in {kind} {name};')
            text = re.sub(r'\b' + symbol + r'\b', name, text)
        elif direction == 'out' and kind == 'vec4':
            slots.add(int(index))
        else:
            raise ValueError(f'{stage} unexpected air port {symbol}')
    count = (4 if 'HAS_EMISSIVE' in flags else 3) if stage in SKY else 1
    if stage == 'cloudsVolTraceF' and 'CLOUDS_VOL_STILL' not in flags:
        count = 2
    if slots != set(range(count)):
        raise ValueError(f'{stage} changed MRT locations')
    return _visible(SERVICES, text) + _visible(decls, text) + text.strip() + '\n'


def stage_source(work, name):
    if name not in FLAGS:
        return HEADER + adapt(work, name, ())
    variants = []
    for flags in FLAGS[name]:
        condition = ' && '.join('defined(' + value + ')' for value in flags)
        marker = (('#elif ' if variants else '#if ') + condition + '\n') if flags else '#else\n'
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


def dependencies(stage, flags):
    if stage == 'skyF':
        return ['environment/srgbF']
    if stage in ('cloudsVolTraceF', 'cloudShadowVolF'):
        return [VOLUME, 'environment/srgbF']
    if stage not in ('waterF', 'underWaterF', 'waterHazeF', 'hazeF'):
        return []
    uses = ['environment/srgbF', 'deferred/globalF', 'windlight/atmosphericsVarsF', 'windlight/atmosphericsF',
            'environment/waterFogF', 'windlight/atmosphericsFuncs']
    if stage != 'underWaterF':
        uses.append('deferred/deferredUtil')
    if stage == 'waterF':
        uses.append('../class2/deferred/reflectionProbeF')
        if 'HAS_SUN_SHADOW' in flags:
            uses.append('deferred/shadowUtil')
    return uses


def _linked(units, name):
    if name in units:
        return units[name]
    defines = '#define SUN_SHADOW 1\n' if name == 'deferred/shadowUtil' else ''
    return '#version 460\n#define FRAGMENT_SHADER 1\n' + defines + (
        CLASS1 / (name + '.glsl')).read_text(encoding='utf-8')


def outputs():
    from shaders import build
    build.compiler_version()
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        units, caller = libraries(work)
        srgb = '#version 460\n' + (CLASS1 / 'environment/srgbF.glsl').read_text(encoding='utf-8')
        _validate(work, [caller, *units.values(), srgb])
        units[VOLUME] = volume_library(work)
        files = {OUTPUT / (LOGICAL[key] + '.glsl'): text for key, text in units.items()}
        for stage in STAGES:
            text = stage_source(work, stage)
            for flags in FLAGS.get(stage, ((),)):
                refs = [_linked(units, lib) for lib in dependencies(stage, flags)]
                _validate(work, [specialize(text, flags), *refs])
            files[OUTPUT / (stage + '.glsl')] = text
        return files
