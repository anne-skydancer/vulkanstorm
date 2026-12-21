# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the viewer's avatar, preview, glow, preprocessing and linked utility programs."""
from pathlib import Path
import re
import tempfile

from shaders.user_interface import BLOCK, CLASS1, EXTENSIONS, HEADER, PORT, SAMPLER, SOURCE, _run


MODULE_ROOT = SOURCE / 'extras'
OUTPUT = CLASS1 / 'slang/extras'
FAMILIES = {
    'objects': ('avatar/avatarF avatar/eyeballF objects/simpleF objects/bumpF objects/impostorF '
                'objects/previewF objects/previewPhysicsF objects/simpleColorF'),
    'avatar': 'deferred/avatarF deferred/impostorF',
    'glow': 'effects/glowV effects/glowF effects/glowExtractV effects/glowExtractF',
    'blur': 'deferred/blurLightV deferred/blurLightF',
    'brdf': 'deferred/genbrdflutV deferred/genbrdflutF',
    'normal': 'deferred/normgenV deferred/normgenF',
    'rlv': 'deferred/rlvV deferred/rlvF',
}
LIT = {'avatar/avatarF', 'avatar/eyeballF', 'objects/simpleF'}
LINKED = LIT | {'deferred/blurLightF', 'deferred/rlvF'}
NAMES = {name: module for module, names in FAMILIES.items() for name in names.split()}
MAPPINGS = {name + '.glsl': 'slang/extras/' + name + '.glsl' for name in NAMES}
SOURCES = {'slang/extras/' + name + '.glsl': 'extras/' + module + '.slang' for name, module in NAMES.items()}
MODULES = set(SOURCES.values())
TYPES = {field: kind for kind, fields in {
    'float': ('minimum_alpha mirror_flag glowStrength minLuminance maxExtractAlpha warmthAmount '
              'dist_factor kern_scale stepX stepY norm_scale'),
    'vec2': 'texcoord0 vary_fragcoord vary_texcoord0 vary_texcoord1 vary_uv glowDelta screen_res delta rlvEffectParam5',
    'vec3': 'position vary_position vary_normal lumWeights warmthWeights kern',
    'vec4': 'color clipPlane vertex_color rlvEffectParam1 rlvEffectParam2 rlvEffectParam4',
    'int': 'bump_code rlvEffectMode',
    'bvec2': 'rlvEffectParam3',
    'sampler2D': 'texture0 texture1 diffuseMap normalMap specularMap glowNoiseMap lightMap srcMap diffuseRect',
}.items() for field in fields.split()}


def _notice(name):
    source = (CLASS1 / (name + '.glsl')).read_text(encoding='utf-8')
    match = re.match(r'/\*\*.*?\*/', source, re.S)
    if not match or 'Copyright' not in match[0]:
        raise ValueError(f'{name} missing its upstream notice')
    notice = match[0]
    if name == 'deferred/genbrdflutF':
        vendor = re.search(r'/\*[^*]*MIT License.*?\*/', source, re.S)
        if not vendor or '2018 Sascha Willems' not in vendor[0]:
            raise ValueError('missing BRDF lookup licence')
        notice += '\n\n' + vendor[0]
    return notice + '\n'


def _check(stage, kind, field):
    expected = TYPES.get(field)
    if stage in ('effects/glowV', 'effects/glowF') and field.startswith('vary_texcoord'):
        expected = 'vec4'
    if expected != kind:
        raise ValueError(f'{stage} unexpected interface {kind} {field}')


def adapt(stage, glsl):
    """Expose named uniforms and ports. Equations are emitted by the compiler."""
    preamble = '#version 460\nlayout(column_major) uniform;\nlayout(column_major) buffer;\n'
    if not glsl.startswith(preamble):
        raise ValueError(f'{stage} unexpected shader layout')
    text = glsl[len(preamble):]
    for block in BLOCK.finditer(text):
        declarations = []
        for field in block[3].strip().splitlines():
            kind, symbol = field.strip().split()
            name, array = re.fullmatch(r'(\w+)_0(\[4\])?;', symbol).groups()
            if bool(array) != (name == 'kern'):
                raise ValueError(f'unexpected uniform array {symbol}')
            _check(stage, kind, name)
            qualified = f'{block[4]}.{name}_0'
            if qualified in text:
                declarations.append(f'uniform {kind} {name}{array or ""};')
                text = text.replace(qualified, name)
        text = text.replace(block[0], '\n'.join(declarations))
    for sampler in SAMPLER.finditer(text):
        _check(stage, sampler[1], sampler[2])
        text = text.replace(sampler[0], f'uniform {sampler[1]} {sampler[2]};')
    for port in PORT.finditer(text):
        slot, direction, kind, symbol, array = port.groups()
        if stage.endswith('F') and direction == 'out':
            if kind != 'vec4' or array:
                raise ValueError(f'{stage} unexpected output {symbol}')
            if NAMES[stage] == 'avatar':
                name = 'surfaceTarget' + slot
            elif stage == 'deferred/genbrdflutF':
                name = 'outColor'
            else:
                name = 'frag_color'
            declaration = f'layout(location = {slot}) out vec4 {name};'
        else:
            name = symbol.removesuffix('_0')
            _check(stage, kind, name)
            declaration = f'{direction} {kind} {name};'
        text = text.replace(port[0], declaration)
        text = re.sub(r'\b' + symbol + r'\b', name, text)
    if any(token in text for token in ('#extension', 'layout(binding', 'uniform block_', 'entryPointParam_')):
        raise ValueError(f'{stage} unmapped interface')
    if stage in LIT and text.count('default_lighting();') != 2:
        raise ValueError(f'{stage} lost its linked lighting call')
    return text.rstrip() + '\n'


def _compile(work, stage, emissive=False, noise=False):
    path = work / ('stage' + EXTENSIONS[stage[-1]])
    module = MODULE_ROOT / (NAMES[stage] + '.slang')
    entry = 'litF' if stage in LIT else stage.split('/')[1]
    _run('slangc', module, '-I', SOURCE / 'world', '-entry', entry, '-target', 'glsl', '-profile', 'glsl_460',
         '-no-mangle', '-matrix-layout-row-major', '-line-directive-mode', 'none',
         f'-DGBUFFER_EMISSIVE={int(emissive)}', f'-DHAS_NOISE={int(noise)}', '-o', path)
    if stage in LINKED:
        # External GL library calls have no standalone SPIR-V entry. The GPU
        # comparison links them with the viewer's complete utility libraries.
        _run('glslangValidator', path)
    else:
        binary = work / 'stage.spv'
        for target, flags in (('opengl4.5', ['-G']), ('vulkan1.2', ['-V', '--target-env', 'vulkan1.2'])):
            _run('glslangValidator', *flags, '-Os', path, '-o', binary)
            _run('spirv-val', '--target-env', target, binary)
    return adapt(stage, path.read_text(encoding='utf-8'))


def outputs():
    from shaders import build
    build.compiler_version()
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        result = {}
        for stage, module in NAMES.items():
            body = _compile(work, stage)
            if module == 'avatar':
                alternate = _compile(work, stage, emissive=True)
                body = '#ifdef HAS_EMISSIVE\n' + alternate + '#else\n' + body + '#endif\n'
            if stage == 'effects/glowExtractF':
                alternate = _compile(work, stage, noise=True)
                body = '#if HAS_NOISE\n' + alternate + '#else\n' + body + '#endif\n'
            result[OUTPUT / (stage + '.glsl')] = HEADER + _notice(stage) + body
        return result
