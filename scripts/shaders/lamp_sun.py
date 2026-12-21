# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the GL sunlight entry points and both shadowUtil link modes."""
from pathlib import Path
import re
import subprocess
import tempfile

from shaders import lamp_directional, lamp_programs


SOURCE = lamp_directional.SOURCE
OUTPUT = lamp_directional.CLASS1 / 'slang/sun'
HEADER = lamp_directional.HEADER
ENTRIES = {'sunLightV': ('sunLight', 0), 'sunLightF': ('sunResolve', 0),
           'sunLightSSAOF': ('sunResolve', 1)}
MAPPINGS = {f'deferred/{name}.glsl': f'slang/sun/{name}.glsl'
            for name in (*ENTRIES, 'shadowUtil')}
SOURCES = {path: 'lighting/' + ('pcf' if 'shadowUtil' in path else 'sun') + '.slang'
           for path in MAPPINGS.values()}
MODULES = set(SOURCES.values()) | {'lighting/shadowCommon.slang'}
EXPORTS = {
    'checkCommon': ('shadowUVScale', 'shadowDepthScale', 'shadowTexelMetres', 'shadowWorldBias',
                    'shadowPlaneGradient', 'shadowNormalOffsetPos', 'shadowReceiverGeometry'),
    'checkPCF': ('sampleDirectionalShadow', 'sampleSpotShadow'),
}


def compile_stage(work, module, entry, *defines):
    source = SOURCE / 'lighting' / (module + '.slang')
    unit = work / (module + '.glsl')
    subprocess.run(['slangc', source, '-I', SOURCE, '-entry', entry, '-target', 'glsl',
                    '-profile', 'glsl_460', '-no-mangle', '-line-directive-mode', 'none',
                    *defines, '-o', unit], check=True)
    text = unit.read_text(encoding='utf-8')
    version = '#version 460\nlayout(row_major) uniform;\nlayout(row_major) buffer;\n'
    if not text.startswith(version):
        raise ValueError(f'Unexpected shader version or matrix layout: {entry}')
    text = text[len(version):]
    if 'SLANG_ParameterGroup_' in text:
        text = lamp_programs.parameters(text)
    if entry in EXPORTS:
        text = lamp_programs.library(text, entry, EXPORTS[entry])
        # Preserve sampler2DShadow and the viewer's named texture slots.
        text = re.sub(r'layout\(binding = \d+\)\n(?=uniform sampler2DShadow )', '', text)
    else:
        text = lamp_programs.interface(text, entry)
    if 'layout(' in text or 'ParameterGroup' in text or '#version' in text:
        raise ValueError(f'Unexpected explicit bindings in {entry}')
    return text.strip() + '\n'


def library(work):
    # Slang specializes each independently linked object. Keep exactly
    # the runtime switches LLViewerShaderMgr sets before linking the GL units.
    def common(depth):
        return compile_stage(work, 'shadowCommon', 'checkCommon', f'-DNO_DEPTH={int(not depth)}')

    def legacy(sun, spot):
        return compile_stage(work, 'pcf', 'checkPCF', f'-DSUN={sun}', f'-DSPOT={spot}')

    return ''.join([
        HEADER, lamp_programs.attribution(SOURCE, 'pcf'),
        '#if defined(SHADOW_COMMON) && defined(SUN_SHADOW)\n',
        '#if defined(SHADOW_COMMON_NO_DEPTH)\n', common(False),
        '#else\n', common(True), '#endif\n#endif\n',
        '#if !defined(SHADOW_COMMON_ONLY)\n',
        '#if defined(SUN_SHADOW) && defined(SPOT_SHADOW)\n', legacy(1, 1),
        '#elif defined(SUN_SHADOW)\n', legacy(1, 0),
        '#elif defined(SPOT_SHADOW)\n', legacy(0, 1),
        '#else\n', legacy(0, 0),
        '#endif\n#endif\n',
    ])


def validate(work, stages):
    def check(name, defines=''):
        suffix = 'vert' if name.endswith('V') else 'frag'
        target = work / f'{name}.{suffix}'
        target.write_bytes(stages[name].replace('/*[EXTRA_CODE_HERE]*/', defines).encode())
        proc = subprocess.run(['glslangValidator', target], stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True)
        if proc.returncode:
            raise ValueError(proc.stdout)

    for name in ENTRIES:
        check(name)
    for sun in ('', '#define SUN_SHADOW 1\n'):
        for spot in ('', '#define SPOT_SHADOW 1\n'):
            check('shadowUtil', sun + spot)
    common = ('#define SHADOW_COMMON 1\n#define SHADOW_COMMON_ONLY 1\n#define SUN_SHADOW 1\n'
              '#define SHADOW_GRAD_MAX 10000.\n#define SHADOW_NORMAL_OFFSET_TEXELS 1.\n')
    check('shadowUtil', common)
    check('shadowUtil', common + '#define SHADOW_COMMON_NO_DEPTH 1\n')


def outputs():
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        notices = lamp_programs.attribution(SOURCE, 'sun')
        stages = {name: HEADER + notices + compile_stage(work, 'sun', entry, f'-DSSAO={ao}')
                  for name, (entry, ao) in ENTRIES.items()}
        stages['shadowUtil'] = library(work)
        validate(work, stages)
    return {OUTPUT / (name + '.glsl'): stage for name, stage in stages.items()}
