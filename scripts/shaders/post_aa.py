# SPDX-License-Identifier: GPL-3.0-or-later
"""Publish the viewer's PC FXAA, color SMAA 1x and non-scaling RGB CAS programs."""
from pathlib import Path
import re
import tempfile

from shaders.user_interface import BLOCK, CLASS1, EXTENSIONS, HEADER, PORT, SAMPLER, SOURCE, _run, specialize


OUTPUT = CLASS1 / 'slang/aa'
FXAA = (12, 23, 28, 39)
SMAA = ('SMAA_PRESET_LOW', 'SMAA_PRESET_MEDIUM', 'SMAA_PRESET_HIGH', 'SMAA_PRESET_ULTRA')
PASSES = ('SMAAEdgeDetect', 'SMAABlendWeights', 'SMAANeighborhoodBlend')
ENTRY = {'SMAAEdgeDetectV': 'edgeCoordinates', 'SMAAEdgeDetectF': 'colorEdges',
         'SMAABlendWeightsV': 'lineCoordinates', 'SMAABlendWeightsF': 'blendWeights',
         'SMAANeighborhoodBlendV': 'blendCoordinates', 'SMAANeighborhoodBlendF': 'blendNeighborhood'}
FILES = {'CASF': 'cas', 'fxaaF': 'fxaa', 'SMAA': 'smaa', **dict.fromkeys(ENTRY, 'smaa')}
MAPPINGS = {f'deferred/{name}.glsl': f'slang/aa/{name}.glsl' for name in FILES}
SOURCES = {f'slang/aa/{name}.glsl': f'aa/{module}.slang' for name, module in FILES.items()}
MODULES = set(SOURCES.values())
FIELDS = {'cas_param_1': 'uvec4', 'out_screen_res': 'vec2', 'gamma': 'float',
          'SMAA_RT_METRICS': 'vec4', 'rcp_screen_res': 'vec2'}
TEXTURES = {'diffuseMap', 'depthMap', 'diffuseRect', 'areaTex', 'searchTex', 'edgesTex', 'blendTex'}
INPUTS = {'vary_fragcoord': 'vec2', 'vary_tc': 'vec2', 'vary_texcoord0': 'vec2',
          'vary_pixcoord': 'vec2', 'vary_offset': 'vec4', 'position': 'vec3'}


def notice(name):
    path = SOURCE / 'aa' / (FILES[name] + '.slang')
    source = path.read_text(encoding='utf-8')
    _, marker, tail = source.partition('// Upstream notices for the algorithm adapted below.\n')
    licenses, end, _ = tail.partition('// End upstream notices.')
    vendor = {'smaa': 'Jorge Jimenez', 'cas': 'Michal Drobot', 'fxaa': 'NVIDIA CORPORATION'}
    if not marker or not end or vendor[FILES[name]] not in licenses or '$/LicenseInfo$' not in licenses:
        raise ValueError(f'{path} missing upstream notices')
    if name in ENTRY:
        # Preserve the individual Linden entry notice as well as the algorithm licence.
        original = (CLASS1 / 'deferred' / (name + '.glsl')).read_text(encoding='utf-8')
        owner = original[:original.index('*/') + 2]
        licenses = owner + licenses[licenses.index('*/') + 2:]
    return licenses


def _compile(work, stage, flags):
    file = work / ('check' + EXTENSIONS[stage[-1]])
    path = SOURCE / 'aa' / (FILES[stage] + '.slang')
    _run('slangc', path, '-entry', stage, '-target', 'glsl', '-profile', 'glsl_460', '-no-mangle',
         '-matrix-layout-row-major', '-line-directive-mode', 'none', *('-D' + flag for flag in flags), '-o', file)
    binary = work / 'check.spv'
    for target, options in (('opengl4.5', ['-G']), ('vulkan1.2', ['-V', '--target-env', 'vulkan1.2'])):
        _run('glslangValidator', *options, '-Os', file, '-o', binary)
        _run('spirv-val', '--target-env', target, binary)
    return file.read_text(encoding='utf-8')


def adapt(stage, glsl):
    preamble = '#version 460\nlayout(column_major) uniform;\nlayout(column_major) buffer;\n'
    if not glsl.startswith(preamble):
        raise ValueError('unknown AA shader version or layout')
    text = glsl[len(preamble):]
    for block in BLOCK.finditer(text):
        uniforms = []
        for line in block[3].strip().splitlines():
            kind, field = line.strip().removesuffix('_0;').split()
            if FIELDS.get(field) != kind:
                raise ValueError(f'unexpected AA uniform {kind} {field}')
            token = f'{block[4]}.{field}_0'
            if token in text:
                uniforms.append(f'uniform {kind} {field};')
                text = text.replace(token, field)
        text = text.replace(block[0], '\n'.join(uniforms))
    for sampler in SAMPLER.finditer(text):
        if sampler[1] != 'sampler2D' or sampler[2] not in TEXTURES:
            raise ValueError(f'unexpected AA texture {sampler[0]}')
        text = text.replace(sampler[0], f'uniform sampler2D {sampler[2]};')
    if re.search(r'layout\(binding|uniform block_|#extension', text):
        raise ValueError(f'unmapped uniform in {stage}')
    # Keep one shared library attached to each of the three SMAA programs.
    # Only the declarations and stage linkage differ from the standalone IR.
    library = ''
    if stage in ENTRY:
        split = text.index('layout(location')
        library, text = text[:split].strip(), text[split:]
        signature = re.search(r'^(?:void|vec[24]) ' + ENTRY[stage] + r'_0\([^)]*\)', library, re.M)
        if not signature:
            raise ValueError(f'missing SMAA function for {stage}')
        text = signature[0] + ';\n' + text
    for port in PORT.finditer(text):
        slot, direction, kind, symbol, array = port.groups()
        if stage.endswith('F') and direction == 'out':
            if kind != 'vec4' or slot != '0':
                raise ValueError('unexpected AA color output')
            name, declaration = 'frag_color', 'layout(location = 0) out vec4 frag_color;'
        else:
            name = symbol.removesuffix('_0')
            if INPUTS.get(name) != kind:
                raise ValueError(f'unexpected AA port {kind} {symbol}')
            declaration = f'{direction} {kind} {name}{array or ""};'
        text = text.replace(port[0], declaration)
        text = re.sub(r'\b' + symbol + r'\b', name, text)
    if 'entryPointParam_' in text or re.search(r'layout\(location = \d+\)\s+(?:in|out) (?!vec4 frag_color)', text):
        raise ValueError(f'unmapped AA port in {stage}')
    return text.rstrip() + '\n', library


def _library(objects):
    declarations = set()
    functions = []
    for obj in objects:
        declarations.update(re.findall(r'^uniform \w+ \w+;', obj, re.M))
        functions.append(re.sub(r'^uniform \w+ \w+;', '', obj, flags=re.M).strip())
    return '\n'.join(sorted(declarations) + functions) + '\n'


def _choose(variants):
    if len(set(variants.values())) == 1:
        return next(iter(variants.values()))
    blocks = []
    for condition, source in variants.items():
        blocks.append(('#elif ' if blocks else '#if ') + condition + '\n' + source)
    return ''.join(blocks) + '#else\n#error Unsupported anti-aliasing preset\n#endif\n'


def cases():
    for legacy in (False, True):
        yield 'CAS', ({'LEGACY_GAMMA': 1} if legacy else {})
    for preset in FXAA:
        yield 'fxaa', {'FXAA_QUALITY__PRESET': preset, 'FXAA_GLSL_400': 1}
    for quality in SMAA:
        for name in PASSES:
            yield name, {quality: 1, 'SMAA_GLSL_4': 1, 'SMAA_PREDICATION': 0, 'SMAA_REPROJECTION': 0}


def _link(work, stages):
    for name, flags in cases():
        files = []
        for kind in ('V', 'F'):
            stage = name + kind
            defines = dict(flags, **{'VERTEX_SHADER' if kind == 'V' else 'FRAGMENT_SHADER': 1})
            path = work / ('display' + EXTENSIONS[kind])
            if stage in stages:
                text = specialize(stages[stage], defines)
            else:
                vs = 'postDeferredV' if name == 'fxaa' else 'postDeferredNoTCV'
                text = '#version 420\n' + (CLASS1 / 'deferred' / (vs + '.glsl')).read_text(encoding='utf-8')
            path.write_bytes(text.encode())
            files.append(path)
            if name in PASSES:
                helper = work / ('smaa' + EXTENSIONS[kind])
                helper.write_bytes(specialize(stages['SMAA'], defines).encode())
                files.append(helper)
        _run('glslangValidator', '-l', *files)


def outputs():
    from shaders import build
    build.compiler_version()
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        def compile_stage(name, *flags):
            return adapt(name, _compile(work, name, flags))

        stages = {
            'CASF': ('#ifdef LEGACY_GAMMA\n' + compile_stage('CASF', 'LEGACY_GAMMA=1')[0] +
                     '#else\n' + compile_stage('CASF')[0] + '#endif\n'),
            'fxaaF': _choose({f'FXAA_QUALITY__PRESET == {quality}': compile_stage('fxaaF', f'QUALITY={quality}')[0]
                              for quality in FXAA}),
        }
        sources = {key: {} for key in (*ENTRY, 'SMAA')}
        for level, flag in enumerate(SMAA):
            objects = {'V': [], 'F': []}
            condition = f'defined({flag})'
            for name in ENTRY:
                main, library = compile_stage(name, f'QUALITY={level}')
                sources[name][condition] = main
                objects[name[-1]].append(library)
            sources['SMAA'][condition] = ('#ifdef VERTEX_SHADER\n' + _library(objects['V']) +
                                          '#else\n' + _library(objects['F']) + '#endif\n')
        stages.update({name: _choose(variants) for name, variants in sources.items()})
        stages['SMAA'] = ('#if SMAA_REPROJECTION || SMAA_PREDICATION\n'
                          '#error The viewer supports SMAA 1x color edges only\n#endif\n' + stages['SMAA'])
        stages = {name: HEADER + notice(name) + body for name, body in stages.items()}
        _link(work, stages)
        return {OUTPUT / (name + '.glsl'): body for name, body in stages.items()}
