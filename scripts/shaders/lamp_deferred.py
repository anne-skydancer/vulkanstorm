# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the GL 4.6 shared lighting objects and deferred shading passes."""
from itertools import product
from pathlib import Path
import re
import subprocess
import tempfile

from shaders import lamp_directional, lamp_programs


SOURCE = lamp_directional.SOURCE
OUTPUT = lamp_directional.CLASS1 / 'slang/gbuffer_light'
HEADER = lamp_directional.HEADER
# Logical name -> source, entry, permutations used by LLViewerShaderMgr.
STAGES = {
    'globalF': ('globalFragment', 'checkGlobal', ()),
    'deferredUtil': ('deferred', 'checkDeferred', ('MULTIPLY',)),
    'gbufferUtil': ('gbuffer', 'checkSurface', ('EMISSIVE',)),
    'aoUtil': ('ambientOcclusion', 'checkAO', ()),
    'softenLightV': ('soften', 'softenVertex', ()),
    'softenLightF': ('soften', 'softenFragment', ('SUN', 'SSAO', 'EMISSIVE')),
    'screenSpaceRefl1': ('screenReflection', 'checkSSR', ()),
    'screenSpaceRefl3': ('screenReflection', 'checkSSR', ('TRANSPARENT',)),
    'screenSpaceReflPostV': ('reflectionPost', 'reflectionVertex', ()),
    'screenSpaceReflPostF': ('reflectionPost', 'reflectionFragment', ()),
    'reflectionProbe2': ('probes', 'checkProbes', ()),
    'reflectionProbe3': ('probes', 'checkProbes', ('LOCAL', 'SCREEN', 'HERO')),
}
SWITCHES = {'MULTIPLY': 'SHADOW_NL_MULTIPLY', 'SUN': 'HAS_SUN_SHADOW',
            'SSAO': 'HAS_SSAO', 'EMISSIVE': 'HAS_EMISSIVE', 'TRANSPARENT': 'TRANSPARENT_SURFACE',
            'LOCAL': 'REFMAP_LEVEL', 'SCREEN': 'SSR', 'HERO': 'HERO_PROBES'}
EXPORTS = {
    'checkGlobal': ('mirrorClip', 'encodeNormal', 'decodeNormal'),
    'checkDeferred': (
        'BRDF', 'calcDiffuseSpecular', 'calcHalfVectors', 'calcLegacyDistanceAttenuation',
        'clampHDRRange', 'clipProjectedLightVars', 'getDepth', 'getNorm', 'getNormRaw',
        'getPosition', 'getPositionWithDepth', 'getPositionWithNDC', 'getProjectedLightAmbiance',
        'getProjectedLightDiffuseColor', 'getScreenCoord', 'getScreenXY', 'hue_to_rgb',
        'linearDepth', 'linearDepth01', 'pbrBaseLight', 'pbrCalcPointLightOrSpotLight',
        'pbrIbl', 'pbrPunctual', 'sunShadowedDiffuse', 'texture2DLodSpecular', 'waterClip'),
    'checkSurface': ('getGBuffer',),
    'checkAO': ('calcAmbientOcclusion',),
    'checkSSR': ('random', 'tapScreenSpaceReflection'),
    'checkProbes': ('sampleReflectionProbes', 'sampleReflectionProbesWater',
                    'sampleReflectionProbesLegacy', 'applyGlossEnv', 'applyLegacyEnv',
                    'sampleReflectionProbesDebug'),
}
ALIASES = {
    'screenSpaceRefl1': 'class1/deferred/screenSpaceReflUtil.glsl',
    'screenSpaceRefl3': 'class3/deferred/screenSpaceReflUtil.glsl',
    'reflectionProbe2': 'class2/deferred/reflectionProbeF.glsl',
    'reflectionProbe3': 'class3/deferred/reflectionProbeF.glsl',
}
MAPPINGS = {ALIASES.get(name, f'deferred/{name}.glsl'): f'slang/gbuffer_light/{name}.glsl'
            for name in STAGES}
SOURCES = {f'slang/gbuffer_light/{name}.glsl': f'lighting/{module}.slang'
           for name, (module, _, _) in STAGES.items()}
MODULES = set(SOURCES.values())

# Test interface provided at run time by LLShaderMgr.
INTERFACE = (
    'struct GBufferInfo { vec4 albedo; vec4 specular; vec3 normal; vec4 emissive; '
    'float gbufferFlag; float envIntensity; };\n'
    '#define GBUFFER_FLAG_SKIP_ATMOS 0.0\n#define GBUFFER_FLAG_HAS_PBR 0.67\n'
    '#define GBUFFER_FLAG_HAS_HDRI 1.0\n#define GET_GBUFFER_FLAG(data, flag) (abs(data-flag)<0.1)\n'
)


def reflection_interface(text):
    # Slang specializes a sampler parameter by erasing it, moving that
    # function below the test varyings. The viewer's public signature
    # includes the compatibility sampler even when the pass reads sceneMap.
    before, tail = text.split('layout(location = 0)\nout ')
    varyings, implementation = tail.split('float tapScreenSpaceReflection_0(')
    body, driver = implementation.split('void main()')
    params, rest = body.split(')', 1)
    args = params.split(', ')
    if len(args) != 6 or not args[4].startswith('inout vec4 '):
        raise ValueError('Unexpected SSR specialization')
    args.insert(5, 'sampler2D source')
    text = (before + 'float tapScreenSpaceReflection_0(' + ', '.join(args) + ')' + rest +
            'layout(location = 0)\nout ' + varyings + 'void main()' + driver)
    if 'POISSON3D_SAMPLES_0' in text:
        text, count = re.subn(r'const vec3 +POISSON3D_SAMPLES_0\[128\] = vec3\[\]\(',
                              'uniform vec3 POISSON3D_SAMPLES_0[128] = vec3[](\n    ', text)
        if count != 1:
            raise ValueError('Unexpected SSR table size or initializers')
        text = text.replace('POISSON3D_SAMPLES_0', 'POISSON3D_SAMPLES')
        text = text.replace('), vec3(', '),\n    vec3(')
    return text


def compile_stage(work, name, module, entry, defines):
    source = SOURCE / 'lighting' / (module + '.slang')
    unit = work / (module + '.glsl')
    options = [f'-D{k}={v}' for k, v in defines.items()]
    if entry == 'softenVertex':
        options += ['-DSUN=0', '-DSSAO=0', '-DEMISSIVE=0']
    if entry == 'checkSSR':
        options += ['-DTRACE=' + str(int(name == 'screenSpaceRefl3'))]
    if entry == 'checkProbes':
        options += ['-DARRAY_PROBES=' + str(int(name == 'reflectionProbe3'))]
    subprocess.run(['slangc', source, '-I', SOURCE, '-entry', entry, '-target', 'glsl',
                    '-profile', 'glsl_460', '-no-mangle', '-line-directive-mode', 'none',
                    *options, '-o', unit], check=True)
    text = unit.read_text(encoding='utf-8')
    if name == 'reflectionProbe3':
        text = text.replace('#extension GL_ARB_texture_cube_map_array : require\n', '')
    version = '#version 460\nlayout(row_major) uniform;\nlayout(row_major) buffer;\n'
    if not text.startswith(version):
        raise ValueError(f'Unexpected shader version or matrix layout: {entry}')
    text = text[len(version):]
    if name == 'reflectionProbe3':
        # Keep the viewer's std140 block and its existing C++ name. All
        # other probe settings still bind via independent uniforms.
        block, = [b for b in lamp_programs.BLOCK.finditer(text) if b[1] == 'ReflectionProbes']
        fields = block[2].replace('mat4x4', 'mat4')
        text = text[:block.start()] + 'layout (std140) uniform ReflectionProbes\n{\n' + fields + '};\n' + text[block.end():]
        text = text.replace('ReflectionProbes.', '')
    if 'SLANG_ParameterGroup_' in text:
        text = lamp_programs.parameters(text)
    text = re.sub(r'layout\(binding = \d+\)\n(?=uniform sampler\w+ )', '', text)
    if entry == 'checkSSR':
        text = reflection_interface(text)
    if entry == 'reflectionVertex':
        text = text.replace('layout(location = 1)\nout vec3 entryPointParam_reflectionVertex_camera_ray_0;',
                            'out vec3 camera_ray;')
        text = text.replace('entryPointParam_reflectionVertex_camera_ray_0', 'camera_ray')
    if entry in EXPORTS:
        text = lamp_programs.library(text, entry, EXPORTS[entry])
    else:
        text = lamp_programs.interface(text, entry)
    if entry in ('checkSurface', 'softenFragment'):
        text, count = re.subn(r'struct GBufferInfo_0\n\{[^{}]+\};\n', '', text)
        if count != 1:
            raise ValueError(f'Unexpected G-buffer declaration in {entry}')
        text = text.replace('GBufferInfo_0', 'GBufferInfo')
        text = re.sub(r'\.(albedo|specular|normal|emissive|gbufferFlag|envIntensity)_0\b', r'.\1', text)
    if 'layout(' in text or 'ParameterGroup' in text or '#version' in text:
        raise ValueError(f'Unexpected explicit bindings in {entry}')
    return text.strip() + '\n'


def validate(work, name, stage, permutations):
    file = work / (name + ('.vert' if name.endswith('V') else '.frag'))
    for settings in permutations:
        defines = ''.join(f'#define {SWITCHES[k]} 1\n' for k, v in settings.items() if v)
        file.write_bytes(stage.replace('/*[EXTRA_CODE_HERE]*/', INTERFACE + defines).encode())
        proc = subprocess.run(['glslangValidator', file], stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True)
        if proc.returncode:
            raise ValueError(proc.stdout)


def stage(work, name):
    module, entry, switches = STAGES[name]
    permutations = [dict(zip(switches, bits)) for bits in product((1, 0), repeat=len(switches))]
    parts = [HEADER, lamp_programs.attribution(SOURCE, module)]
    for index, defines in enumerate(permutations):
        if switches:
            condition = ' && '.join(('' if v else '!') +
                                    ('(REFMAP_LEVEL > 0)' if k == 'LOCAL' else f'defined({SWITCHES[k]})')
                                    for k, v in defines.items())
            parts.append(('#if ' if not index else '#elif ') + condition + '\n')
        parts.append(compile_stage(work, name, module, entry, defines))
    if switches:
        parts.append('#endif\n')
    text = ''.join(parts)
    validate(work, name, text, permutations)
    return text


def outputs():
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        return {OUTPUT / (name + '.glsl'): stage(work, name) for name in STAGES}
