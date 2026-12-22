# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate and dual-target SPIR-V-validate single-unit Area 5 MeshStore vertex shaders."""
from itertools import product
from pathlib import Path
import re
import subprocess
import tempfile

from shaders import world_helpers
from shaders.interface import Interface

CLASS1 = world_helpers.CLASS1
OUTPUT = CLASS1 / 'slang/mesh'
SOURCE = world_helpers.SOURCE
HEADER = world_helpers.HEADER
MODULE = 'world/meshStore.slang'
MODULES = (MODULE, 'post/meshCoverage.slang')

STAGES = {
    'meshSunShadowV':       (('SOLID_SUN_ONLY',), ('MESH_PULL', 'HAS_SKIN')),
    'meshSunShadowMaskV':   ((),                  ('MESH_PULL', 'HAS_SKIN', 'GLTF_MASK')),
    'meshLocalShadowV':     ((),                  ('MESH_PULL', 'TEXTURED', 'MASKED', 'GLTF_MASK')),
    'meshOcclusionV':       (('OCCLUSION_ONLY',), ('MESH_PULL', 'HAS_SKIN')),
    'meshHighlightV':       ((),                  ('MESH_PULL', 'HAS_SKIN')),
    'meshPbrV':             ((),                  ('MESH_PULL', 'HAS_SKIN')),
    'meshDiffuseV':         ((),                  ('MESH_PULL', 'HAS_SKIN')),
    'meshBumpV':            ((),                  ('MESH_PULL', 'HAS_SKIN')),
    'meshPostBumpV':        (('POST_BUMP_STAGE',),('MESH_PULL', 'HAS_SKIN')),
    'meshMaterialV':        ((),                  ('MESH_PULL', 'HAS_SKIN', 'HAS_NORMAL_MAP', 'HAS_SPECULAR_MAP', 'ALPHA_MOTION')),
    'meshFullbrightV':      ((),                  ('MESH_PULL', 'HAS_SKIN', 'EMISSIVE', 'ALPHA_MOTION')),
    'meshFullbrightShinyV': ((),                  ('MESH_PULL', 'HAS_SKIN')),
    'meshPbrGlowV':         ((),                  ('MESH_PULL', 'HAS_SKIN')),
    'meshAlphaV':           ((),                  ('MESH_PULL', 'HAS_SKIN', 'ALPHA_MOTION')),
    'meshPbrAlphaV':        ((),                  ('MESH_PULL', 'HAS_SKIN', 'ALPHA_MOTION')),
}

INVARIANT_STAGES = set(STAGES) - {'meshSunShadowV', 'meshSunShadowMaskV'}

ATMOSPHERE = ('windlight/atmosphericsVarsV', 'environment/srgbF', 'windlight/atmosphericsFuncs',
              'windlight/atmosphericsV')

SERVICES = {
    'calcAtmospherics': 'void calcAtmospherics(vec3);',
    'texture_transform': 'vec2 texture_transform(vec2, vec4[2], mat4);',
    'tangent_space_transform': 'vec4 tangent_space_transform(vec4, vec3, vec4[2], mat4);',
}

OUTPUT_VARYINGS = {
    'meshTriangleOrigin': 'uvec2',
    'vary_position': 'vec3',
    'vary_normal': 'vec3',
    'vary_norm': 'vec3',
    'vary_tangent': 'vec3',
    'vary_sign': 'float',
    'vary_fragcoord': 'vec3',
    'vary_mat0': 'vec3',
    'vary_mat1': 'vec3',
    'vary_mat2': 'vec3',
    'vertex_color': 'vec4',
    'vertex_emissive': 'vec4',
    'vary_texcoord0': 'vec2',
    'vary_texcoord1': 'vec2',
    'vary_texcoord2': 'vec2',
    'base_color_texcoord': 'vec2',
    'normal_texcoord': 'vec2',
    'metallic_roughness_texcoord': 'vec2',
    'emissive_texcoord': 'vec2',
    'vary_texture_index': 'int',
    'post_pos': 'vec4',
    'target_pos_x': 'float',
    'motionPrevious': 'vec4',
}

INPUT_LOCATIONS = {
    0: ('vec3', 'streamIn_inPosition'),
    1: ('vec3', 'streamIn_inNormal'),
    2: ('vec4', 'streamIn_inTangent'),
    3: ('vec2', 'streamIn_inUV0'),
    4: ('vec4', 'streamIn_inWeights'),
    5: ('vec4', 'order_inTint'),
    6: ('vec4', 'order_inGlow'),
    7: ('uvec4', 'order_inOrderA'),
    8: ('uvec2', 'order_inOrderB'),
}

POSE_BLOCK = re.compile(
    r'struct MeshPoseUniforms_0\s*\{[^}]+\};\s*layout\(binding = 9\)\s*'
    r'layout\(std140\) uniform block_MeshPoseUniforms_0\s*\{([^}]+)\}poseUniforms;'
)
MOTION_BLOCK = re.compile(
    r'struct MeshMotionUniforms_0\s*\{[^}]+\};\s*layout\(binding = 10\)\s*'
    r'layout\(std140\) uniform block_MeshMotionUniforms_0\s*\{([^}]+)\}motionUniforms;'
)
STAGE_BLOCK = re.compile(
    r'struct MeshStageUniforms_0\s*\{[^}]+\};\s*layout\(binding = 12\)\s*'
    r'layout\(std140\) uniform block_MeshStageUniforms_0\s*\{([^}]+)\}stageUniforms;'
)
VIEW_BLOCK = re.compile(
    r'layout\(binding = 8\)\s*layout\(std140\) uniform block_MeshViewData_0\s*\{'
)
OUT_PORT = re.compile(
    r'((?:centroid\s+|flat\s+)?)layout\(location = \d+\)\s+((?:centroid\s+|flat\s+)?)out (\w+)\s+((\w+)_\d+);'
)
IN_PORT = re.compile(
    r'layout\(location = (\d+)\)\s+in (\w+)\s+(\w+);'
)


def _run(*cmd):
    return subprocess.check_output(cmd, stderr=subprocess.STDOUT).decode('utf-8')


def variants(stage):
    _, flags = STAGES[stage]
    if stage == 'meshLocalShadowV':
        # Only valid combinations: solid (), textured ('TEXTURED',), classic mask ('MASKED',), PBR mask ('MASKED', 'GLTF_MASK')
        modes = (('MASKED', 'GLTF_MASK'), ('MASKED',), ('TEXTURED',), ())
        return tuple((('MESH_PULL',) if pull else ()) + mode
                     for pull in (True, False) for mode in modes)
    return tuple(tuple(name for name, use in zip(flags, mask) if use)
                 for mask in product((True, False), repeat=len(flags)))


def adapt(stage, glsl, flags):
    if not glsl.startswith('#version 460\n'):
        raise ValueError(f'{stage} requires GLSL 460')
    text = glsl[len('#version 460\n'):]
    text = text.removeprefix('#extension GL_ARB_shader_draw_parameters : require\n')
    matrix_hdr = 'layout(column_major) uniform;\nlayout(column_major) buffer;\n'
    if not text.startswith(matrix_hdr):
        raise ValueError(f'{stage} requires column_major uniform/buffer layout')
    text = text[len(matrix_hdr):]

    # Strip prelude invariant so generate() places one top-level invariant gl_Position;
    text = text.replace('invariant gl_Position;\n', '')

    # Replace Vulkan gl_VertexIndex - gl_BaseVertex with Core GLSL 460 gl_VertexID - gl_BaseVertex
    text = text.replace('gl_VertexIndex - gl_BaseVertex', 'gl_VertexID - gl_BaseVertex')
    if 'gl_VertexIndex' in text:
        raise ValueError(f'{stage} retained Vulkan gl_VertexIndex')

    # Map MeshViewData UBO to OpenGL UBO Slot 8 named MeshViewBlock (never overlaps UBOs 0..3 or SSBOs 0..7)
    if not VIEW_BLOCK.search(text):
        raise ValueError(f'{stage} missing MeshViewData UBO')
    text = VIEW_BLOCK.sub('layout(std140, binding = 8) uniform MeshViewBlock\n{', text, count=1)

    # Map rigged pose uniform fallback block to loose viewer uniforms (matrixPalette, displayPose, motionPalette)
    pose_match = POSE_BLOCK.search(text)
    if pose_match:
        decls = ['uniform mat3x4 matrixPalette[110];', 'uniform int displayPose;']
        text = re.sub(r'\bposeUniforms\.matrixPalette_\d+\b', 'matrixPalette', text)
        text = re.sub(r'\bposeUniforms\.displayPose_\d+\b', 'displayPose', text)
        if 'motionPalette_' in pose_match.group(1):
            decls.append('uniform mat3x4 motionPalette[110];')
            text = re.sub(r'\bposeUniforms\.motionPalette_\d+\b', 'motionPalette', text)
        text = POSE_BLOCK.sub('\n'.join(decls), text, count=1)

    # Map motion uniform block to loose viewer uniforms (motionModelView, motionProjection, motionValid)
    motion_match = MOTION_BLOCK.search(text)
    if motion_match:
        decls = [
            'uniform mat4x4 motionModelView;',
            'uniform mat4x4 motionProjection;',
            'uniform int motionValid;',
        ]
        text = re.sub(r'\bmotionUniforms\.motionModelView_\d+\b', 'motionModelView', text)
        text = re.sub(r'\bmotionUniforms\.motionProjection_\d+\b', 'motionProjection', text)
        text = re.sub(r'\bmotionUniforms\.motionValid_\d+\b', 'motionValid', text)
        text = MOTION_BLOCK.sub('\n'.join(decls), text, count=1)

    # Map per-stage scalar uniforms (shadow_target_width, highlight_channel) out of UBO to loose uniforms (S5)
    stage_match = STAGE_BLOCK.search(text)
    if stage_match:
        decls = []
        if 'shadow_target_width_' in stage_match.group(1):
            decls.append('uniform float shadow_target_width;')
            text = re.sub(r'\bstageUniforms\.shadow_target_width_\d+\b', 'shadow_target_width', text)
        if 'highlight_channel_' in stage_match.group(1):
            decls.append('uniform int highlight_channel;')
            text = re.sub(r'\bstageUniforms\.highlight_channel_\d+\b', 'highlight_channel', text)
        text = STAGE_BLOCK.sub('\n'.join(decls), text, count=1)

    # Verify input layout locations 0..8
    for in_match in IN_PORT.finditer(text):
        loc, kind, sym = int(in_match.group(1)), in_match.group(2), in_match.group(3)
        expected = INPUT_LOCATIONS.get(loc)
        if not expected or expected[0] != kind or not sym.startswith(expected[1]):
            raise ValueError(f'{stage} unexpected input location {loc}: {kind} {sym}')

    # Strip output layout(location = N) so fragment stages link cleanly by varying name
    for out_match in list(OUT_PORT.finditer(text)):
        qual1, qual2, kind, symbol, name = out_match.groups()
        qual = qual1 + qual2
        name = name.removeprefix(f'entryPointParam_{stage}_')
        expected_kind = OUTPUT_VARYINGS.get(name)
        if stage == 'meshFullbrightShinyV' and name == 'vary_texcoord1':
            expected_kind = 'vec3'
        if expected_kind != kind:
            raise ValueError(f'{stage} unexpected output {name} of type {kind}, expected {expected_kind}')
        text = text.replace(out_match.group(0), f'{qual}out {kind} {name};')
        text = re.sub(r'\b' + re.escape(symbol) + r'\b', name, text)

    if any(tok in text for tok in ('#extension', 'uniform block_', 'entryPointParam_', 'poseUniforms.', 'motionUniforms.', 'stageUniforms.')):
        raise ValueError(f'{stage} has unmapped GL interface tokens')
    if text.count('void main()') != 1:
        raise ValueError(f'{stage} requires a unique main() entry')
    if 'HAS_SKIN' in flags and 'getObjectSkinnedTransform' in text:
        raise ValueError(f'{stage} must inline skinning in a single GL compilation unit')

    required = [proto for fn_name, proto in SERVICES.items() if re.search(r'\b' + fn_name + r'\(', text)]
    return ''.join(line + '\n' for line in required) + text.rstrip() + '\n'


def _parts(work, stage, flags):
    fixed, _ = STAGES[stage]
    path = work / f'{stage}.vert'
    out = _run('slangc', SOURCE / MODULE, '-I', SOURCE, '-entry', stage,
               '-target', 'glsl', '-profile', 'glsl_460', '-no-mangle',
               '-matrix-layout-row-major', '-line-directive-mode', 'none',
               *('-D' + f + '=1' for f in (*fixed, *flags)), '-o', path)
    if 'warning[' in out:
        raise ValueError(f'slangc emitted warning on {stage} {flags}:\n{out}')
    return adapt(stage, path.read_text(encoding='utf-8'), flags).split('void main()')


def generate(work, stage):
    choices = [(flags, _parts(work, stage, flags)) for flags in variants(stage)]

    def select(index):
        result = []
        for flags, pieces in choices:
            if not flags:
                result.append('#else\n')
            else:
                terms = [f'defined({f})' for f in flags]
                result.append(('#elif ' if result else '#if ') + ' && '.join(terms) + '\n')
            result.append(pieces[index].strip() + '\n')
        return ''.join(result) + '#endif\n'

    prefix = 'layout(column_major) uniform;\nlayout(column_major) buffer;\n'
    if stage in INVARIANT_STAGES:
        prefix += 'invariant gl_Position;\n'
    return HEADER + prefix + select(0) + 'void main()\n' + select(1)


def path_for(stage):
    return OUTPUT / f'{stage}.glsl'


def specialize(text, flags):
    defs = ''.join(f'#define {f} 1\n' for f in flags)
    return text.replace('#version 460\n', '#version 460\n' + defs, 1)


def _verify_spirv(stage, flags, assembly):
    ir = Interface(assembly)
    positions = [var for var, ptr, storage in ir.variables if storage == 'Output' and
                 ir.tags[ir.types[ptr][2], '0'].get('BuiltIn') == ['Position']]
    if len(positions) != 1:
        raise ValueError(f'{stage} expected one BuiltIn Position output')
    has_invariant = 'Invariant' in ir.tags[ir.types[next(
        ptr for var, ptr, _ in ir.variables if var == positions[0])][2], '0']

    if stage in INVARIANT_STAGES:
        if not has_invariant:
            raise ValueError(f'{stage} {flags} lost Invariant on gl_Position')
    elif 'HAS_SKIN' not in flags:
        # 49-sun-parity.md: Unrigged directional shadow casters MUST NOT declare Invariant.
        if has_invariant:
            raise ValueError(f'{stage} {flags} must omit Invariant on unrigged sun shadow')

    no_contraction_count = assembly.count(' NoContraction')
    min_expected = 2 if 'HAS_SKIN' in flags else 7
    if no_contraction_count < min_expected:
        raise ValueError(f'{stage} {flags} expected >= {min_expected} NoContraction ops, got {no_contraction_count}')


def _validate(work, stage, flags, generated, helpers):
    files = []

    def attach(text):
        path = work / f'mesh_unit_{len(files)}.vert'
        path.write_bytes(text.encode('utf-8'))
        files.append(path)

    source = specialize(generated[path_for(stage)], flags)
    attach(source)
    active = _run('glslangValidator', '-E', files[0])

    if 'calcAtmospherics(' in active:
        for name in ATMOSPHERE:
            helper = world_helpers.TABLE.get(name + '.glsl')
            if helper:
                attach(helpers[helper])
            else:
                attach('#version 460\n' + (CLASS1 / (name + '.glsl')).read_text(encoding='utf-8-sig'))
    if 'texture_transform(' in active or 'tangent_space_transform(' in active:
        attach(helpers[CLASS1 / 'slang/world/textureUtilV.glsl'])

    binary = work / 'mesh_stage.spv'
    for target, options in (
            ('opengl4.5', ['-G']),
            ('vulkan1.2', ['-V', '--target-env', 'vulkan1.2', '-R',
                           '--set-default-uniform-block', 'MeshLooseUniforms', '0', '11'])):
        _run('glslangValidator', *options, '--auto-map-locations', '--auto-map-bindings',
             '-Os', '-l', *files, '-o', binary)
        _run('spirv-val', '--target-env', target, binary)
        if target == 'vulkan1.2':
            _verify_spirv(stage, flags, _run('spirv-dis', '--raw-id', binary))


def coverage_helper(work):
    """Keep the original mask function and use Slang's mesh entry to supply its ordinal."""
    from shaders import post
    compiled = post._compile(work, 'meshCoverage', 'validateMeshCoverage')
    call = re.search(r'alpha_stochastic_mask_0\(opacity_\d+, (.*), gl_FragCoord.xy\);', compiled)
    if not call or 'gl_PrimitiveID' not in call[1] or 'meshTriangleOrigin_' not in call[1]:
        raise ValueError('missing mesh coverage ordinal')
    ordinal = re.sub(r'\bmeshTriangleOrigin_\d+\b', 'meshTriangleOrigin', call[1])
    helper = post._libraries(compiled)['alphaStochasticF']
    if helper.count('uint(gl_PrimitiveID)') != 1:
        raise ValueError('unexpected primitive ID ABI')
    return (HEADER + post.LICENSE + 'flat in uvec2 meshTriangleOrigin;\n' +
            helper.replace('uint(gl_PrimitiveID)', '(' + ordinal + ')'))


def outputs(helpers=None):
    from shaders import build
    build.compiler_version()
    if helpers is None:
        helpers = world_helpers.outputs()
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        generated = {path_for(name): generate(work, name) for name in STAGES}
        generated[path_for('meshCoverageF')] = coverage_helper(work)
        for stage in STAGES:
            for flags in variants(stage):
                _validate(work, stage, flags, generated, helpers)
        return generated
