# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate the world vertex programs with the viewer's separately linked services."""
from itertools import product
from pathlib import Path
import re
import subprocess
import tempfile

from shaders import world_helpers
from shaders.interface import Interface

CLASS1 = world_helpers.CLASS1
OUTPUT = CLASS1 / 'slang/geometry'
SOURCE = world_helpers.SOURCE
HEADER = world_helpers.HEADER
FAMILIES = {
    'world/drawGeometry.slang': 'diffuseV diffuseNoColorV bumpV avatarEyesV treeV materialV impostorV terrainV',
    'world/alphaGeometry.slang': 'alphaV pbralphaV pbropaqueV pbrglowV fullbrightV fullbrightShinyV emissiveV',
    'world/avatarDraw.slang': 'avatarV avatar/avatarV avatar/eyeballV',
    'world/skyDraw.slang': 'skyV cloudsV cloudsVolCompositeV moonV sunDiscV starsV',
    'world/waterDraw.slang': 'environment/waterV waterHazeV',
    'world/terrainDraw.slang': 'pbrterrainV',
    'world/gltfDraw.slang': 'gltf/pbrmetallicroughnessV',
    'world/opacityMotion.slang': 'alphaStochasticMotionV',
    'world/casters.slang': ('shadowV shadowSkinnedV shadowCubeV shadowAlphaMaskV pbrShadowAlphaMaskV '
                            'treeShadowV treeShadowSkinnedV avatarShadowV avatarAlphaShadowV'),
    'world/objectDraw.slang': ('objects/bumpV objects/impostorV objects/simpleNoAtmosV objects/simpleNoColorV '
                               'objects/previewV objects/previewPhysicsV'),
}
MODULES = {*FAMILIES, 'world/surfaceDraw.slang'}
ENTRIES = {name: source for source, names in FAMILIES.items() for name in names.split()}
MAPPINGS = {('' if '/' in name else 'deferred/') + name + '.glsl':
            'slang/geometry/' + ('' if '/' in name else 'deferred/') + name + '.glsl' for name in ENTRIES}
SOURCES = {path: ENTRIES[key.removeprefix('deferred/').removesuffix('.glsl')] for key, path in MAPPINGS.items()}
ALIASES = {
    'avatarEyesV': ('diffuseV', 'EYES'), 'treeV': ('diffuseV', 'TREE'),
    'emissiveV': ('fullbrightV', 'EMISSIVE'), 'shadowSkinnedV': ('shadowV', 'HAS_SKIN'),
    'treeShadowSkinnedV': ('treeShadowV', 'HAS_SKIN'), 'pbrShadowAlphaMaskV': ('shadowAlphaMaskV', 'GLTF_MASK'),
    'objects/bumpV': ('objectBumpV',), 'objects/impostorV': ('previewPhysicsV',),
    'avatar/avatarV': ('avatarPreviewV',), 'pbropaqueV': ('hudOpaqueV',),
}
SKINNED = {'diffuseV', 'bumpV', 'materialV', 'pbrglowV', 'fullbrightV', 'fullbrightShinyV', 'emissiveV',
           'alphaStochasticMotionV', 'shadowAlphaMaskV', 'pbrShadowAlphaMaskV', 'objects/bumpV', 'objects/previewV'}
PERMUTATIONS = {name: ('HAS_SKIN',) for name in SKINNED}
PERMUTATIONS['materialV'] = ('HAS_SKIN', 'HAS_NORMAL_MAP', 'HAS_SPECULAR_MAP')
PERMUTATIONS['avatarV'] = ('AVATAR_CLOTH',)
PERMUTATIONS['skyV'] = ('HAS_HDRI',)
PERMUTATIONS['pbrterrainV'] = ('THREE_PLANES', 'PAINT_MAP', 'NORMAL_DETAIL')
GLTF = 'gltf/pbrmetallicroughnessV'
PERMUTATIONS[GLTF] = ('HAS_SKIN', 'MULTI_UV', 'ALPHA_BLEND', 'UNLIT')
TERRAIN_FLAGS = {'THREE_PLANES': '(TERRAIN_PLANAR_TEXTURE_SAMPLE_COUNT == 3)',
                 'PAINT_MAP': '(TERRAIN_PAINT_TYPE == 1)', 'NORMAL_DETAIL': '(TERRAIN_PBR_DETAIL >= -2)'}
SPLIT = {'diffuseV', 'diffuseNoColorV', 'bumpV', 'avatarEyesV', 'treeV', 'materialV', 'impostorV',
         'terrainV', 'pbrterrainV', 'alphaV', 'pbralphaV', 'pbropaqueV', 'pbrglowV',
         'fullbrightV', 'fullbrightShinyV', 'emissiveV', GLTF}
MOTION = 'alphaStochasticMotionV'
ATMOSPHERE = ('windlight/atmosphericsVarsV', 'environment/srgbF', 'windlight/atmosphericsFuncs',
              'windlight/atmosphericsV')
LIGHTING = ('lighting/lightFuncV', 'lighting/sumLightsV', '../class3/lighting/lightV')
SPECULAR = ('windlight/atmosphericsHelpersV', 'lighting/lightFuncSpecularV', 'lighting/sumLightsSpecularV',
            'lighting/lightSpecularV')

# GLSL prototypes only. The same calls are served by separately linked
# Slang and viewer units without injecting expressions into compiler output.
SERVICES = {
    'getObjectSkinnedTransform': 'mat4 getObjectSkinnedTransform();',
    'getSkinnedTransform': 'mat4 getSkinnedTransform();',
    'passTextureIndex': 'void passTextureIndex();',
    'calcAtmospherics': 'void calcAtmospherics(vec3);',
    'calcLighting': 'vec4 calcLighting(vec3, vec3, vec4);',
    'calcLightingSpecular': 'vec4 calcLightingSpecular(vec3, vec3, vec4, inout vec4);',
    'setAtmosAttenuation': 'void setAtmosAttenuation(vec3);',
    'setAdditiveColor': 'void setAdditiveColor(vec3);',
    'srgb_to_linear': 'vec3 srgb_to_linear(vec3);',
    'linear_to_srgb_unclamped': 'vec3 linear_to_srgb_unclamped(vec3);',
    'texture_transform': 'vec2 texture_transform(vec2, vec4[2], mat4);',
    'tangent_space_transform': 'vec4 tangent_space_transform(vec4, vec3, vec4[2], mat4);',
    'terrain_texture_transform': 'vec2 terrain_texture_transform(vec2, vec4[2]);',
    'terrain_tangent_space_transform': 'vec4 terrain_tangent_space_transform(vec4, vec3, vec4[2]);',
    'khr_texture_transform': 'vec2 khr_texture_transform(vec2, vec2, float, vec2);',
    'alpha_motion_surface': 'void alpha_motion_surface();',
}
TYPES = {name: kind for kind, names in {
    'float': 'near_clip shadow_target_width vary_sign target_pos_x pos_w region_scale '
             'haze_horizon haze_density cloud_shadow density_multiplier max_y sun_moon_blend '
             'cloud_moon_blend cloud_scale time vary_LightNormPosDot vary_MoonNormPosDot '
             'vary_CloudDensity altitude_blend_factor sun_fade waterHeight',
    'int': 'motionValid gltf_material_id gltf_node_id materialSlots nodeSlots above_water',
    'uvec4': 'joint',
    'vec2': 'texcoord0 texcoord1 texcoord2 vary_texcoord0 vary_texcoord1 vary_texcoord2 '
            'base_color_texcoord normal_texcoord metallic_roughness_texcoord emissive_texcoord vary_texcoord '
            'base_color_uv emissive_uv normal_uv metallic_roughness_uv occlusion_uv '
            'screenpos vary_texcoord3 cloud_parallax waveDir1 waveDir2',
    'vec3': 'position normal pos vary_normal vary_norm vary_tangent vary_position vary_fragcoord '
            'vary_mat0 vary_mat1 vary_mat2 box_center box_size vary_vertex_normal '
            'camPosLocal lightnorm sunlight_color moonlight_color blue_horizon blue_density '
            'glow sun_glow_norm moon_glow_norm cloud_light_transmittance cloud_light_dir cloud_color '
            'vary_HazeColor vary_sky_dir vary_rel_pos vary_CloudColorSun vary_CloudColorAmbient '
            'eyeVec lightDir vary_light_dir',
    'vec4': 'color diffuse_color tangent weight4 emissive vertex_emissive vertex_color post_pos '
            'vertex_position object_plane_s object_plane_t ambient_color motionPrevious '
            'clothing gWindDir gSinWaveParams gGravity refCoord littleWave view',
    'mat3x3': 'normal_matrix',
    'mat4x4': 'modelview_matrix projection_matrix modelview_projection_matrix texture_matrix0 '
              'motionModelView motionProjection',
    'mat3x4[110]': 'motionPalette',
    'vec4[2]': 'texture_base_color_transform texture_normal_transform texture_metallic_roughness_transform '
               'texture_emissive_transform',
    'vec4[8]': 'light_position',
    'vec3[8]': 'light_diffuse',
    'vec4[5]': 'terrain_texture_transforms',
    'vec3[4]': 'vary_tangents',
    'float[4]': 'vary_signs',
}.items() for name in names.split()}
BLOCK = re.compile(r'struct (\w+_0)\s*\{[^}]+\};\s*layout\(binding = (\d+)\)\s*'
                   r'layout\(std140\) uniform block_\1\s*\{([^}]+)\}(\w+);')
PORT = re.compile(r'layout\(location = \d+\)\s+(in|out) (\w+)\s+((\w+)_\d+)(\[\d+\])?;')
SLOTS = {'materialSlots': 'MAX_UBO_VEC4S', 'nodeSlots': 'MAX_NODES_PER_GLTF_OBJECT'}
TABLES = {'materials': ('3', 'GLTFMaterials', 'gltf_material_data', '1024', SLOTS['materialSlots']),
          'nodes': ('4', 'GLTFNodes', 'gltf_nodes', '1023', SLOTS['nodeSlots']),
          'joints': ('4', 'GLTFJoints', 'gltf_joints', '1023', SLOTS['nodeSlots'])}


def _run(*cmd):
    return subprocess.check_output(cmd, stderr=subprocess.STDOUT).decode('utf-8')


def _check(stage, name, kind):
    expected = TYPES.get(name)
    if stage in ('terrainV', 'pbrterrainV') and name in ('vary_texcoord0', 'vary_texcoord1'):
        expected = 'vec4'
    if stage == 'pbrterrainV' and name == 'vary_coords' and kind in ('vec4[2]', 'vec4[10]'):
        expected = kind
    if stage == 'fullbrightShinyV' and name == 'vary_texcoord1':
        expected = 'vec3'
    if stage in ('skyV', 'cloudsV', 'moonV', 'sunDiscV', 'starsV') and name == 'ambient_color':
        expected = 'vec3'
    if (stage, name) in (('skyV', 'vary_position'), ('waterHazeV', 'vary_fragcoord')):
        expected = 'vec4'
    if stage == 'environment/waterV' and name == 'vary_fragcoord':
        expected = 'vec2'
    if kind != expected:
        raise ValueError(f'{stage} unexpected {name} type {kind}, expected {expected}')


def adapt(stage, glsl, flags):
    header = '#version 460\nlayout(column_major) uniform;\nlayout(column_major) buffer;\n'
    if not glsl.startswith(header):
        raise ValueError(f'{stage} needs column-major GLSL 460')
    text = glsl[len(header):]
    for block in BLOCK.finditer(text):
        if stage == GLTF and block[4] in ('materials', 'nodes'):
            key = 'joints' if block[4] == 'nodes' and 'HAS_SKIN' in flags else block[4]
            binding, name, field, size, limit = TABLES[key]
            if block[2] != binding or block[3].split() != ['vec4', f'{field}_0[{size}];']:
                raise ValueError(f'{stage} unexpected {name} table layout')
            decl = f'layout(std140) uniform {name}\n{{\n    vec4 {field}[{limit}];\n}};'
            text = text.replace(block[0], decl).replace(f'{block[4]}.{field}_0', field)
            continue
        if (block[4], block[2]) not in (('draw', '6'), ('lights', '5'), ('history', '6'),
                                       ('cloth', '5'), ('terrain', '5'), ('selection', '5'),
                                       ('sky', '5'), ('ocean', '5')):
            raise ValueError(f'{stage} unexpected draw binding')
        declarations = []
        for field in block[3].strip().splitlines():
            kind, name, shape = re.fullmatch(r'(\w+)\s+(\w+)_0(\[\d+\])?;', field.strip()).groups()
            shape = shape or ''
            _check(stage, name, kind + shape)
            qualified = f'{block[4]}.{name}_0'
            if qualified in text:
                if name in SLOTS:
                    declarations.append(f'const int {name} = {SLOTS[name]};')
                else:
                    declarations.append(f'uniform {kind} {name}{shape};')
                text = text.replace(qualified, name)
        text = text.replace(block[0], '\n'.join(declarations) + '\n')
    for port in PORT.finditer(text):
        direction, kind, symbol, name, shape = port.groups()
        shape = shape or ''
        _check(stage, name, kind + shape)
        text = text.replace(port[0], f'{direction} {kind} {name}{shape};')
        text = re.sub(r'\b' + symbol + r'\b', name, text)
    checked = text.replace('layout(std140) uniform GLTF', '') if stage == GLTF else text
    if any(t in checked for t in ('layout(', '#extension', 'uniform block_', 'entryPointParam_')):
        raise ValueError(f'{stage} unmapped GL interface')
    if text.count('void main()') != 1:
        raise ValueError(f'{stage} missing unique entry point')
    if stage in SPLIT and 'IS_HUD' not in flags and 'IS_AVATAR_SKIN' not in flags:
        if ('modelview_projection_matrix' in text or 'projection_matrix' not in text or
                'modelview_matrix' not in text or text.count('precise vec4 ') < 2):
            raise ValueError(f'{stage} lost separate precise eye and clip operations')
    if stage == MOTION and ('alpha_motion_surface();' not in text or
                            ('HAS_SKIN' in flags) != ('motionPalette[110]' in text)):
        raise ValueError('incomplete motion vertex contract')
    if stage == MOTION and 'HAS_SKIN' in flags:
        posed = re.search(r'precise mat4x4 (\w+) = [^;]+;', text)
        if not posed or not re.search(r'motionPrevious = [^;]+\(' + posed[1] + r'\)\s*\*', text):
            raise ValueError('previous pose must be materialized before the point multiply')
    if stage == GLTF:
        posed = re.search(r'precise mat4x4 (\w+) = [^;]+;', text)
        if not posed or not re.search(r'precise vec4 \w+ = [^;]+\(' + posed[1] + r'\)\s*\*', text):
            raise ValueError('glTF view must be materialized before the point multiply')
        expected = 'GLTFJoints' if 'HAS_SKIN' in flags else 'GLTFNodes'
        if (f'uniform {expected}\n' not in text or 'uniform GLTFMaterials\n' not in text or
                any(f'const int {key} = {limit};' not in text for key, limit in SLOTS.items())):
            raise ValueError('glTF block sizing and selector limits must use the same device defines')
    required = [prototype for name, prototype in SERVICES.items() if re.search(r'\b' + name + r'\(', text)]
    return ''.join(line + '\n' for line in required) + text.rstrip() + '\n'


def variants(stage):
    # Only the three combinations supplied by LLViewerShaderMgr instantiate
    # alphaV. Avatar skinning has its own attribute and palette convention.
    if stage == 'alphaV':
        objects = ('USE_INDEXED_TEX', 'USE_VERTEX_COLOR')
        return (('IS_AVATAR_SKIN',), ('HAS_SKIN', *objects), objects)
    if stage == 'pbralphaV':
        return (('IS_HUD',), ('HAS_SKIN',), ())
    if stage == 'pbropaqueV':
        return (('IS_HUD',),)
    names = PERMUTATIONS.get(stage, ())
    return tuple(tuple(name for name, use in zip(names, mask) if use)
                 for mask in product((True, False), repeat=len(names)))


def _parts(work, stage, flags):
    entry, *fixed = ALIASES.get(stage, (stage.split('/')[-1],))
    path = work / (entry + '.vert')
    _run('slangc', SOURCE / ENTRIES[stage], '-entry', entry, '-target', 'glsl', '-profile', 'glsl_460',
         '-no-mangle', '-matrix-layout-row-major', '-line-directive-mode', 'none',
         *('-D' + flag + '=1' for flag in (*fixed, *flags)), '-o', path)
    return adapt(stage, path.read_text(encoding='utf-8'), flags).split('void main()')


def generate(work, stage):
    choices = [(flags, _parts(work, stage, flags)) for flags in variants(stage)]

    def select(index):
        if len(choices) == 1:
            return choices[0][1][index].strip() + '\n'
        result = []
        for flags, pieces in choices:
            if not flags:
                result.append('#else\n')
            else:
                terms = [TERRAIN_FLAGS.get(f, f'defined({f})') for f in flags]
                result.append(('#elif ' if result else '#if ') + ' && '.join(terms) + '\n')
            result.append(pieces[index].strip() + '\n')
        if choices[-1][0]:
            result.append('#else\n#error Unsupported alpha geometry inputs\n')
        return ''.join(result) + '#endif\n'

    # Keep one literal entry for the lamp clip wrapper, even before the
    # driver's preprocessor selects the static or skinned interface.
    prefix = '#undef main\n' if stage == MOTION else ''
    if stage in SPLIT or stage == MOTION:
        prefix += 'invariant gl_Position;\n'
    return HEADER + prefix + select(0) + 'void main()\n' + select(1)


def path_for(stage):
    return OUTPUT / ('' if '/' in stage else 'deferred') / (stage + '.glsl')


def defines(flags):
    values = {flag: 1 for flag in flags if flag not in TERRAIN_FLAGS}
    values.update(TERRAIN_PLANAR_TEXTURE_SAMPLE_COUNT=3 if 'THREE_PLANES' in flags else 1,
                  TERRAIN_PAINT_TYPE=int('PAINT_MAP' in flags), TERRAIN_PBR_DETAIL=0 if 'NORMAL_DETAIL' in flags else -3)
    values.update(MAX_NODES_PER_GLTF_OBJECT=1023, MAX_UBO_VEC4S=1024)
    return ''.join(f'#define {k} {v}\n' for k, v in values.items())


def specialize(text, flags):
    return text.replace('#version 460\n', '#version 460\n' + defines(flags), 1)


def services(source, indexed=True, ring=False):
    """Linked vertex dependencies, in addition to the program's position producer."""
    source = re.sub(r'\s+\(', '(', source)
    libraries = []
    if 'calcAtmospherics(' in source:
        libraries.extend(ATMOSPHERE)
    elif 'setAtmosAttenuation(' in source:
        libraries.append('windlight/atmosphericsVarsV')
    if 'srgb_to_linear(' in source and 'environment/srgbF' not in libraries:
        libraries.append('environment/srgbF')
    if 'calcLighting(' in source:
        libraries.extend(LIGHTING)
    if 'calcLightingSpecular(' in source:
        libraries.extend(SPECULAR)
    if 'getSkinnedTransform(' in source:
        libraries.append('avatar/avatarSkinV')
    if 'getObjectSkinnedTransform(' in source:
        libraries.append('slang/world/objectSkinRingV' if ring else 'slang/world/objectSkinV')
    if 'texture_transform(' in source:
        libraries.append('slang/world/textureUtilV')
    if 'passTextureIndex(' in source:
        libraries.append('objects/indexedTextureV' if indexed else 'objects/nonindexedTextureV')
    return libraries


def helper_path(name):
    if name == '../class3/lighting/lightV':
        name = 'lighting/lightV'
    if name == 'lighting/sumLightsSpecularV':
        name = 'class1/' + name
    return world_helpers.TABLE.get(name.removeprefix('../') + '.glsl')


def _projection(assembly):
    """Trace the one invariant clip store, ignoring other precise expressions."""
    ir = Interface(assembly)
    positions = [var for var, ptr, storage in ir.variables if storage == 'Output' and
                 ir.tags[ir.types[ptr][2], '0'].get('BuiltIn') == ['Position'] and
                 'Invariant' in ir.tags[ir.types[ptr][2], '0']]
    writes = [value for ptr, values in ir.stores.items() if ir.pointer(ptr)[0] in positions for value in values]
    if len(positions) != 1 or len(writes) != 1:
        raise ValueError('missing invariant vertex position or ambiguous clip store')
    clip = writes[0]
    _, eye = ir.operands(clip, 'OpMatrixTimesVector')
    if ir.instructions.get(eye, (None,))[0] == 'OpCompositeConstruct':
        x, y, z, one = ir.operands(eye, 'OpCompositeConstruct')
        eye = ir.operands(x, 'OpCompositeExtract')[0]
        if (any(ir.operands(v, 'OpCompositeExtract') != [eye, str(i)] for i, v in enumerate((x, y, z))) or
                ir.operands(one, 'OpConstant') != ['1']):
            raise ValueError('skinned projection must use the eye-space point')
    ir.operands(eye, 'OpMatrixTimesVector')
    if any('NoContraction' not in ir.tags[item] for item in (eye, clip)):
        raise ValueError('lost the precise eye or clip multiply')


def _validate(work, stage, flags, generated, helpers):
    files = []

    def attach(text):
        path = work / f'geometry{len(files)}.vert'
        path.write_bytes(text.encode('utf-8'))
        files.append(path)

    source = specialize(generated[path_for(stage)], flags)
    attach(source)
    if stage == MOTION:
        vertex = specialize(generated[path_for('pbralphaV')], flags)
        attach(vertex.replace('#version 460\n', '#version 460\n#define main alpha_motion_surface\n', 1))
    active = '\n'.join(_run('glslangValidator', '-E', path) for path in files)
    for name in services(active):
        path = CLASS1 / (name + '.glsl')
        if helper := helper_path(name):
            attach(helpers[helper])
        elif name.startswith('slang/'):
            attach(helpers[path])
        else:
            attach('#version 460\n' + path.read_text(encoding='utf-8-sig'))
    # Vulkan gives the viewer's loose uniforms an explicit temporary block.
    # Validate the linked code, including the actual separately compiled
    # service bodies. This is a portability check, not a Vulkan runtime ABI.
    binary = work / 'geometry.spv'
    for target, options in (('opengl4.5', ['-G']), ('vulkan1.2', [
            '-V', '--target-env', 'vulkan1.2', '-R', '--set-default-uniform-block', 'Geometry', '0', '6'])):
        _run('glslangValidator', *options, '--auto-map-locations', '--auto-map-bindings',
             '-Os', '-l', *files, '-o', binary)
        _run('spirv-val', '--target-env', target, binary)
        if stage in SPLIT and 'IS_AVATAR_SKIN' not in flags and 'IS_HUD' not in flags:
            _projection(_run('spirv-dis', '--raw-id', binary))


def outputs(helpers=None):
    """Return absolute paths to Slang-produced world vertices. Do not write viewer files."""
    from shaders import build
    build.compiler_version()
    if helpers is None:
        helpers = world_helpers.outputs()
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        generated = {path_for(name): generate(work, name) for name in ENTRIES}
        for stage in ENTRIES:
            for flags in variants(stage):
                _validate(work, stage, flags, generated, helpers)
        return generated
