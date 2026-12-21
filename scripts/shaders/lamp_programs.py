# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the complete deferred lamp programs for the viewer's GL linker."""
import re
import subprocess


PROGRAMS = (
    # module, entry, packed (PBR for tint writers), viewer object
    ('volume', 'lightVolume', False, 'proxyPointV'),
    ('volume', 'lightVolume', True, 'packetLightV'),
    ('point', 'pointLight', False, 'proxyPointF'),
    ('point', 'pointLight', True, 'packetPointF'),
    ('projector', 'projector', True, 'packetSpotF'),
    ('receiver', 'checkReceiver', False, 'proxyLampF'),
    ('receiver', 'checkReceiver', True, 'packetLampF'),
    ('contact', 'checkContact', False, 'lampContactF'),
    ('contact', 'checkContact', True, 'lampContactF'),
    ('transmission', 'writeTint', False, 'tintMaskF'),
    ('transmission', 'writeTint', True, 'tintPBRF'),
)
MODULES = tuple('lighting/' + name + '.slang' for name in sorted(
    {row[0] for row in PROGRAMS} | {'direct', 'screen', 'filter', 'lens', 'caster'}))

# Only the GL interface changes after compilation. The standalone caster
# programs and the independent packet/plane probes keep their existing ABI.
BLOCK = re.compile(
    r'struct SLANG_ParameterGroup_(\w+)_0\n\{\n([^{}]+)\};\n\n'
    r'layout\(binding = \d+\)\nlayout\(std140\) uniform block_SLANG_ParameterGroup_\1_0\n'
    r'\{\n\2\}\1;\n')
VARYING = re.compile(r'(flat )?layout\(location = \d+\)\n(in|out) (\w+) (\w+);')


def parameters(text):
    """Expose the cbuffer values through LLGLSLShader's named uniform slots."""
    match, = BLOCK.finditer(text)
    name, fields = match.groups()
    declarations = ''.join('uniform ' + ' '.join(line.split()) + '\n'
                           for line in fields.replace('mat4x4', 'mat4').splitlines())
    text = BLOCK.sub(declarations, text).replace(name + '.', '')
    # Only the proxy array and the transmission heap have fixed GL bindings.
    text = re.sub(r'layout\(binding = \d+\)\n(?=uniform sampler2D )', '', text)
    return re.sub(r'\bproxyMap\b', 'proxyMap_0', text)


def interface(text, entry):
    """Remove location decorations for the viewer's by-name attribute linker."""
    symbols = {}
    for _, direction, _, symbol in VARYING.findall(text):
        name = re.sub(r'_\d+$', '', symbol)
        if direction == 'out':
            name = name.removeprefix('entryPointParam_' + entry)
            name = name.removeprefix('_') or 'frag_color'
        if name not in ('vary_fragcoord', 'trans_center', 'lampOffset', 'position',
                        'vary_texcoord0', 'vertex_color', 'frag_color', 'texcoord0', 'diffuse_color',
                        'post_pos', 'target_pos_x'):
            raise ValueError(f'Unexpected lamp interface in {entry}: {symbol}')
        symbols[symbol] = name
    text = VARYING.sub(r'\1\2 \3 \4;', text)
    for symbol, name in symbols.items():
        text = re.sub(r'\b' + symbol + r'\b', name, text)
    return text


def library(text, entry, exports):
    # These are independently compiled GL objects. The driver references
    # every export, so Slang keeps its body even when it would be inlined.
    marker = 'layout(location = 0)\nout '
    body, driver = text.split(marker)
    if 'entryPointParam_' + entry not in driver or 'void main()' not in driver:
        raise ValueError(f'Unexpected validation entry for {entry}')
    for name in exports:
        if name + '_0(' not in body:
            raise ValueError(f'Missing lamp export: {name}')
        body = body.replace(name + '_0(', name + '(')
    return body


def adapt(text, module, entry, packet):
    text = text.removeprefix('#version 460\n').removeprefix('#extension GL_ARB_shader_draw_parameters : require\n')
    text = text.removeprefix('layout(row_major) uniform;\nlayout(row_major) buffer;\n')
    if module != 'fullscreen':
        text = parameters(text)
    if module == 'contact':
        # The receiver and contact programs are linked together.
        text = library(text, entry, ('sampleLampWithContact',))
        text = text.replace('saturate_0(', 'lampContactSaturate(')
    elif module == 'receiver':
        exports = ('sampleProjectorShadow', 'sampleLampCube', 'stSpotFilterTile')
        text = library(text, entry, exports + (('lampTintAt',) if packet else ()))
        if text.count('textureGather((proxyMap_0)') != 4 or (
                'layout(binding = 23)\nuniform usampler2DArray proxyMap_0;' not in text):
            raise ValueError('Lamp proxy layout or reconstruction changed')
    else:
        text = interface(text, entry)
        if module == 'volume':
            text = text.replace('gl_VertexIndex - gl_BaseVertex', 'gl_VertexID')
            text = text.replace('gl_InstanceIndex - gl_BaseInstance', 'gl_InstanceID')
        if module in ('point', 'projector', 'multiple'):
            # The viewer injects its own GBufferInfo before all deferred objects.
            text, count = re.subn(r'struct GBufferInfo_0\n\{[^{}]+\};\n', '', text)
            if count != 1:
                raise ValueError(f'Unexpected G-buffer declaration in {entry}')
            text = text.replace('GBufferInfo_0', 'GBufferInfo')
            text = re.sub(r'\.(albedo|specular|normal|emissive|gbufferFlag|envIntensity)_0\b', r'.\1', text)
        if module == 'multiple':
            text, count = re.subn(r'uniform vec4 (light|light_col)\[16\];', r'uniform vec4 \1[LIGHT_COUNT];', text)
            if count != 2 or text.count('(LIGHT_COUNT)') != 2:
                raise ValueError('The loop and array sizes must use the same LIGHT_COUNT')
    if packet and module != 'transmission' and 'uniform vec4 lampData[352];' not in text:
        raise ValueError(f'Packet size changed in {entry}')
    if 'layout(location' in text or '#version' in text or 'ParameterGroup' in text:
        raise ValueError(f'Unexpected explicit GL bindings in {entry}')
    return text.strip() + '\n'


def validate(path, body, module, light_count=16):
    """Check each final translation unit. Shared definitions link in the GL fixture."""
    declarations = '#version 460 core\n'
    if module == 'multiple':
        declarations += f'#define LIGHT_COUNT {light_count}\n'
    if module in ('point', 'projector', 'multiple'):
        declarations += ('struct GBufferInfo { vec4 albedo; vec4 specular; vec3 normal; vec4 emissive; '
                         'float gbufferFlag; float envIntensity; };\n'
                         'bool GET_GBUFFER_FLAG(float, float);\nconst float GBUFFER_FLAG_HAS_PBR = 0.67;\n')
    if module == 'receiver':
        declarations += ('#define SHADOW_BIAS_TEXELS 1.0\n#define SHADOW_NORMAL_OFFSET_TEXELS 1.0\n'
                         '#define SHADOW_PLANE_BIAS_MAX_TEXELS 8.0\n')
    if module == 'transmission':
        declarations += 'vec4 diffuseLookup(vec2);\n'
    path.write_bytes((declarations + body).encode())
    result = subprocess.run(['glslangValidator', path], stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True)
    if result.returncode:
        raise ValueError(f'Lamp stage {path.name} failed: {result.stdout}')


def emit(work, source, name, module, entry, packet=False, scalar=False, pool=False, fullscreen=False):
    path = source / 'lighting' / (module + '.slang')
    flags = {'PBR' if module == 'transmission' else 'PACKET': packet,
             'SCALAR': scalar, 'POOL': pool, 'FULLSCREEN': fullscreen}
    unit = work / (name + str(int(packet)) + ('.vert' if name.endswith('V') else '.frag'))
    subprocess.run(['slangc', path, '-I', source, '-entry', entry,
                    *(f'-D{flag}={int(active)}' for flag, active in flags.items()),
                    '-target', 'glsl', '-profile', 'glsl_460', '-no-mangle',
                    '-line-directive-mode', 'none', '-o', unit], check=True)
    text = adapt(unit.read_text(encoding='utf-8'), module, entry, packet)
    validate(unit, text, module)
    if module == 'multiple':
        validate(unit, text, module, 1)
    return text


def attribution(source, module):
    path = source / 'lighting' / (module + '.slang')
    return ''.join(notice + '\n' for notice in re.findall(r'/\*.*?\*/', path.read_text(encoding='utf-8'), re.S)
                   if 'Copyright' in notice)


def outputs(work, source, common, point, header):
    stages = {}
    contacts = {}
    for module, entry, packet, name in PROGRAMS:
        text = emit(work, source, name, module, entry, packet)
        if module == 'contact':
            contacts[packet] = text
            continue
        folder = point if module in ('volume', 'point', 'projector') else common
        # Preserve the attribution of the reference equations in the outputs.
        notices = attribution(source, module)
        if module in ('point', 'projector'):
            notices += '/*[EXTRA_CODE_HERE]*/\n'
        stages[folder / (name + '.glsl')] = header + notices + text
    stages[common / 'lampContactF.glsl'] = (
        header + '#undef sampleProjectorShadow\n#ifdef PACKET_LAMP\n' + contacts[True]
        + '#else\n' + contacts[False] + '#endif\n')
    return stages
