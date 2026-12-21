# SPDX-License-Identifier: GPL-3.0-or-later
"""Pair original and generated world draws on a private Windows OpenGL 4.6 context.

Run python -B scripts/tests/renderer_world_geometry_gl.py with NumPy,
glslangValidator, slangc, and clang++ or g++. Transform feedback compares
every assigned varying before clipping. Fragment tests exercise the full
G-buffer and the vertex/fragment split in atmospheric transmission.
"""
import ctypes as C
from functools import lru_cache
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from unittest.mock import patch

import numpy as np

import renderer_pbr_vertex_gl as p
from renderer_pbr_vertex_gl import I, P, S, U, VERTEX, fn, use
import slang_simple as simple
import slang_gbuffer
from slang_gbuffer import FRAGMENT, GENERATED, SHAPE, capture, release, target

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from shaders import world_geometry as g

BASE = '#version 420\n#define MAX_JOINTS_PER_MESH_OBJECT 110\n'
ATTRIBUTES = {**p.ATTRIBS, 'texcoord1': 3, 'texcoord2': 4, 'weight': 9, 'emissive': 11,
              'texture_index': 12, 'clothing': 7, 'joint': 13}


@lru_cache(maxsize=1)
def lens_wrapper(work):
    source = work / 'lens.cpp'
    source.write_text(r'''
#include "lllampclip.h"
#include <iostream>
int main()
{
    std::vector<std::string> lines;
    for (std::string line; std::getline(std::cin, line);) lines.push_back(line + "\n");
    if (!lllampclip::wrap(lines, false)) return 1;
    for (const auto& line : lines) std::cout << line;
}
''', encoding='utf-8')
    exe = source.with_suffix('.exe')
    compiler = shutil.which('clang++') or shutil.which('g++')
    subprocess.run([compiler, '-std=c++17', '-I', g.SOURCE.parent.parent / 'llrender', source, '-o', exe],
                   check=True, cwd=work)
    return exe


@lru_cache(maxsize=None)
def sources(stage, flags, generated, motion=False, indexed=True, clip=None):
    def vertex(name):
        if generated:
            return g.specialize(g.path_for(name).read_text(encoding='utf-8'), flags)
        original = ('' if '/' in name else 'deferred/') + name + '.glsl'
        path, = g.CLASS1.parent.glob('class*/' + original)
        return BASE + g.defines(flags) + path.read_text(encoding='utf-8')

    text = vertex(stage)
    if motion:
        text = re.sub(r'(#version \d+\n)', r'\1#define main alpha_motion_surface\n', text, count=1)
    if clip:
        text = subprocess.check_output([lens_wrapper(clip)], input=text, text=True)
    active = subprocess.check_output(['glslangValidator', '--stdin', '-E', '-S', 'vert'],
                                     input=text, text=True)
    stages = [(VERTEX, text)]
    if motion:
        stages.append((VERTEX, vertex(g.MOTION)))
    for service in g.services(active, indexed):
        if service == 'lighting/sumLightsSpecularV' and 'SPECULAR_CLASS3' in flags:
            service = '../class3/' + service
        if generated and (helper := g.helper_path(service)):
            stages.append((VERTEX, helper.read_text(encoding='utf-8')))
            continue
        if generated and service == 'environment/srgbF':
            service = 'slang/post/srgbF'
        if not generated:
            service = {'slang/world/textureUtilV': 'deferred/textureUtilV',
                       'slang/world/objectSkinV': 'avatar/objectSkinV'}.get(service, service)
        header = '' if service.startswith('slang/') else BASE
        stages.append((VERTEX, header + (g.CLASS1 / (service + '.glsl')).read_text(encoding='utf-8')))
    return stages, active


def outputs(active, indexed, motion):
    result = {'gl_Position': 4}
    pattern = (r'^\s*(?:(?:flat|centroid)\s+)?out\s+(vec[234]|float)\s*(?:\[\s*(\d+)\s*\])?'
               r'\s*(\w+)\s*(?:\[\s*(\d+)\s*\])?\s*;')
    for kind, before, name, after in re.findall(pattern, active, re.M):
        result[name] = (int(kind[-1]) if kind != 'float' else 1) * int(before or after or 1)
    if indexed and 'passTextureIndex' in active:
        result['vary_texture_index'] = 1
    if 'calcAtmospherics' in active or 'setAtmosAttenuation' in active:
        result['vary_AdditiveColor'] = result['vary_AtmosAttenuation'] = 3
    if motion:
        result['motionPrevious'] = 4
    return result


def feedback(stages, fields):
    program = p.program(stages)
    for attr, index in ATTRIBUTES.items():
        fn('glBindAttribLocation', None, U, U, C.c_char_p)(program, index, attr.encode())
    names = (C.c_char_p * len(fields))(*(field.encode() for field in fields))
    fn('glTransformFeedbackVaryings', None, U, I, P, U)(program, len(fields), names, 0x8C8C)
    fn('glLinkProgram', None, U)(program)
    ok = I()
    fn('glGetProgramiv', None, U, U, P)(program, 0x8B82, C.byref(ok))
    if not ok.value:
        log = C.create_string_buffer(8192)
        fn('glGetProgramInfoLog', None, U, I, P, P)(program, len(log), None, log)
        raise AssertionError(log.value.decode())
    return program


def fill(shader, vao, pose, view, projection, valid, preview):
    use(shader)
    p.bind_geometry(shader, vao)
    for name, offset in (('emissive', 3), ('weight', 20), ('clothing', 3), ('texture_index', 0)):
        loc = fn('glGetAttribLocation', I, U, C.c_char_p)(shader, name.encode())
        if loc < 0:
            continue
        if name == 'texture_index':
            fn('glVertexArrayAttribIFormat', None, U, U, I, U, U)(vao, loc, 1, 0x1404, 0)
        else:
            fn('glVertexArrayAttribFormat', None, U, U, I, U, C.c_ubyte, U)(vao, loc, 4, 0x1406, 0, offset*4)
        fn('glVertexArrayAttribBinding', None, U, U, U)(vao, loc, int(name == 'texture_index'))
        fn('glEnableVertexArrayAttrib', None, U, U)(vao, loc)

    def loc(name):
        return fn('glGetUniformLocation', I, U, C.c_char_p)(shader, name.encode())

    tex = np.eye(4, dtype='f')
    tex[[0, 1, 3], :2] = ((.82, .31), (-.16, 1.3), (.28, -.43))
    for name, value in (('modelview_matrix', view), ('motionModelView', view),
                        ('projection_matrix', projection), ('motionProjection', projection),
                        ('modelview_projection_matrix', p.precompose(projection, view)), ('texture_matrix0', tex)):
        if loc(name) >= 0:
            p.matrix(shader, name, 4, value)
    if loc('normal_matrix') >= 0:
        p.matrix(shader, 'normal_matrix', 3, np.linalg.inv(np.asarray(view).reshape(4, 4)[:3, :3]).T)
    for name in ('matrixPalette', 'motionPalette'):
        if loc(name) < 0:
            continue
        if loc(name + '[109]') >= 0:
            p.matrix(shader, name, '3x4', pose, p.JOINTS)
        else:
            # Classic avatar joints are three arrays of 15 vec4 rows.
            rows = np.ascontiguousarray(pose[:15].transpose(1, 0, 2))
            fn('glUniform4fv', None, I, I, P)(loc(name), 45, rows.ctypes.data)
    fn('glUniform1i', None, I, I)(loc('motionValid'), valid)
    fn('glUniform3f', None, I, C.c_float, C.c_float, C.c_float)(loc('lampLens'), -.7, .31, -.04)
    for name, scalar in (('near_clip', .03), ('shadow_target_width', 512.), ('region_scale', 256.)):
        fn('glUniform1f', None, I, C.c_float)(loc(name), scalar)
    for i, name in enumerate(p.MAPS):
        mapping = np.array([-.87, 1.2 + i, .19 * i, 0, .13 * i, -.24, 0, 0], 'f')
        fn('glUniform4fv', None, I, I, P)(loc('texture_' + name + '_transform'), 2, mapping.ctypes.data)
    mapping = np.array([[.25, .75, .1, -.23, .79], [-1., .11, -.45, .05, -.094],
                        [.43, -1.02, .92, .4, .9], [0., 0., 0., .35, -.1]], dtype='f')
    fn('glUniform4fv', None, I, I, P)(loc('terrain_texture_transforms'), 5, mapping.ctypes.data)
    for name in ('box_center', 'box_size', 'object_plane_s', 'object_plane_t', 'color', 'ambient_color',
                 'gWindDir', 'gSinWaveParams', 'gGravity',
                 'light_diffuse', 'light_position', 'light_attenuation'):
        n = 3 if (name.startswith('box_') or name == 'light_diffuse' or
                  (name == 'ambient_color' and not preview)) else 4
        count = 8 if name.startswith('light_') else 1
        values = np.linspace(.09, .92, n*count, dtype='f')
        fn(f'glUniform{n}fv', None, I, I, P)(loc(name), count, values.ctypes.data)


def fill_environment(shader, case):
    def location(name):
        return fn('glGetUniformLocation', I, U, C.c_char_p)(shader, name.encode())

    fn('glUniform1i', None, I, I)(location('above_water'), case % 2)
    for name, value in {
        'cloud_shadow': (.05, .91, .45)[case], 'haze_horizon': .24, 'haze_density': .06,
        'density_multiplier': .00051, 'distance_multiplier': 1.12, 'max_y': 2200.,
        'scene_light_strength': 1.25, 'sun_moon_blend': (0., .45, 1.)[case],
        'cloud_moon_blend': (0., .12, 1.)[case], 'moon_glow_factor': .08, 'sun_moon_glow_factor': .52,
        'time': (-1.84, 15.26, 4194.125)[case], 'waterHeight': 23.45, 'cloud_scale': .337,
    }.items():
        fn('glUniform1f', None, I, C.c_float)(location(name), value)
    for name, vector in {
        'cloud_parallax': (-.21, .03), 'waveDir1': (.56, -.37), 'waveDir2': (-.84, .13),
        'lightDir': (.11, -.23, .95), 'eyeVec': (10., 4.1, 25.),
        'camPosLocal': (6., 53., -8.), 'lightnorm': (.41, .83, .25),
        'sunlight_color': (1.42, .83, .41), 'moonlight_color': (.13, .11, .38),
        'primary_light_color': (.79, .41, .17), 'primary_light_dir': (.51, -.7, .31),
        'sun_glow_norm': (.45, .73, .32), 'moon_glow_norm': (-.49, -.7, -.38),
        'sun_dir': (.33, .84, .19), 'moon_dir': (-.2, -.8, -.23), 'glow': (2.13, .41, -.71),
        'cloud_light_dir': (.24, .81, .26), 'cloud_light_transmittance': (.67, .13, .24),
        'cloud_color': (.93, .69, .74), 'blue_horizon': (.29, .41, .56), 'blue_density': (.17, .13, .91),
    }.items():
        values = np.asarray(vector, 'f')
        fn(f'glUniform{len(vector)}fv', None, I, I, P)(location(name), 1, values.ctypes.data)


def scene_data(programs, vao, data, pose):
    data[:, 20:] = np.abs(data[:, 20:]) + .01
    data[:, 20:] /= np.sum(data[:, 20:], axis=1, keepdims=True)
    joints = np.random.default_rng(8149).integers(0, 341, (p.N, 4), dtype='uint32')
    joints[0] = (0, 1, 340, 0xffffffff)
    nodes = np.resize(pose, (341, 3, 4))
    materials = np.zeros((1024, 4), 'f')
    for slot in range(1024 // 12):
        for channel in range(5):
            index = slot * 12 + channel * 2
            materials[index] = (1 + slot * .025, -1.7, .135 * channel, .083 * slot)
            materials[index+1] = (-.17, channel % 2, 0, 0)
    index, table, models = map(p.create_buffer, (joints, materials, nodes))
    fn('glVertexArrayVertexBuffer', None, U, U, U, S, I)(vao, 2, index, 0, 16)
    for shader in programs:
        attr = fn('glGetAttribLocation', I, U, C.c_char_p)(shader, b'joint')
        if attr >= 0:
            fn('glVertexArrayAttribIFormat', None, U, U, I, U, U)(vao, attr, 4, 0x1405, 0)
            fn('glVertexArrayAttribBinding', None, U, U, U)(vao, attr, 2)
            fn('glEnableVertexArrayAttrib', None, U, U)(vao, attr)
        name = b'GLTFJoints' if attr >= 0 else b'GLTFNodes'
        for slot, block, buffer, data_bytes in ((3, b'GLTFMaterials', table, materials.nbytes),
                                                (4, name, models, nodes.nbytes)):
            loc = fn('glGetUniformBlockIndex', U, U, C.c_char_p)(shader, block)
            assert loc != 0xffffffff
            size = I()
            fn('glGetActiveUniformBlockiv', None, U, U, U, P)(shader, loc, 0x8A40, C.byref(size))
            assert size.value == data_bytes
            fn('glUniformBlockBinding', None, U, U, U)(shader, loc, slot)
            fn('glBindBufferBase', None, U, U, U)(0x8A11, slot, buffer)
    return [index, table, models]


def compare_vertices(stage, flags, motion=False, indexed=True, clip=None):
    setup = [sources(stage, flags, generated, motion, indexed, clip) for generated in (False, True)]
    fields = [outputs(text, indexed, motion) for _, text in setup]
    assert fields[0] == fields[1], (stage, flags, fields)
    fields = fields[0]
    if stage == 'environment/waterV':
        # Declared in both, left unassigned by the original, absent at link.
        assert fields.pop('vary_fragcoord') == 2
    if clip:
        fields['gl_ClipDistance[0]'] = 1
    # Triplanar terrain can export over 64 floats. GL limits transform
    # feedback independently of the vertex-to-fragment interface. Read
    # complete varyings in batches without skipping any output or pose.
    limit = I()
    fn('glGetIntegerv', None, U, P)(0x8C8A, C.byref(limit))
    groups = [{}]
    for name, count in fields.items():
        assert count <= limit.value, (stage, name, limit.value)
        if sum(groups[-1].values()) + count > limit.value:
            groups.append({})
        groups[-1][name] = count
    return sum(compare_group(stage, flags, setup, group) for group in groups)


def compare_group(stage, flags, setup, fields):
    motion = 'motionPrevious' in fields
    programs = [feedback(stages, fields) for stages, _ in setup]
    skin = 'HAS_SKIN' in flags or 'SkinnedV' in stage or 'getSkinnedTransform' in setup[0][1]
    data, pose = p.inputs(skin or stage == g.GLTF, 3576.24)
    if g.ENTRIES[stage].endswith(('skyDraw.slang', 'waterDraw.slang')):
        data[:, :3] = np.random.default_rng(42).uniform(-600., 600., (p.N, 3))
        data[::5, :2] *= 8
        data[0, 1] = 3  # Exactly on the sky horizon.
    data[:, 20] = np.abs(data[:, 20]) % 15 if 'getSkinnedTransform' in setup[0][1] else data[:, 20]
    values = np.empty((p.N, sum(fields.values())), 'f')
    indices = np.arange(p.N, dtype='i') % 4
    vao = U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    extra = scene_data(programs, vao, data, pose[p.OFFSET:]) if stage == g.GLTF else []
    vbo, stream, result = map(p.create_buffer, (data, indices, values))
    for slot, buf, stride in ((0, vbo, data.strides[0]), (1, stream, 4)):
        fn('glVertexArrayVertexBuffer', None, U, U, U, S, I)(vao, slot, buf, 0, stride)
    bind = fn('glBindBufferBase', None, U, U, U)
    bind(p.FEEDBACK, 0, result)

    def read(program, view, projection, valid, case):
        fill(program, vao, pose[p.OFFSET:], view, projection, valid, stage == 'objects/previewV')
        if ('vary_AdditiveColor' in fields or
                g.ENTRIES[stage].endswith(('skyDraw.slang', 'waterDraw.slang'))):
            fill_environment(program, case)
        if stage == g.GLTF:
            for name in (b'gltf_material_id', b'gltf_node_id'):
                loc = fn('glGetUniformLocation', I, U, C.c_char_p)(program, name)
                fn('glUniform1i', None, I, I)(loc, (-1, 3, 2000)[case])
        fn('glClearNamedBufferData', None, U, U, U, U, P)(
            result, 0x822E, 0x1903, 0x1406, C.byref(C.c_float(float('nan'))))
        fn('glBeginTransformFeedback', None, U)(0)
        fn('glDrawArrays', None, U, I, I)(0, 0, p.N)
        fn('glEndTransformFeedback', None)()
        # Submit the transform feedback before the CPU readback. WSLg can
        # otherwise wait indefinitely on a batch still open in the driver.
        fn('glFlush', None)()
        fn('glGetNamedBufferSubData', None, U, S, S, P)(result, 0, values.nbytes, values.ctypes.data)
        if stage == 'pbrterrainV' and 'PAINT_MAP' not in flags and 'vary_texcoord0' in fields:
            # Only zw are assigned and sampled for the first heightmap ramp.
            first = sum(size for name, size in fields.items()
                        if list(fields).index(name) < list(fields).index('vary_texcoord0'))
            values[:, first:first + 2] = 0
        assert not fn('glGetError', U)() and np.isfinite(values[:, :-4] if motion else values).all()
        if motion:
            previous = values[:, -4:]
            if not valid:
                assert not np.count_nonzero(previous)
            elif skin:
                assert np.isnan(previous[2]).all() and np.isfinite(previous[0]).all()
            else:
                assert np.isfinite(previous).all()
        return values.copy()

    angles = p.CAMERAS[::3]
    for i, pair in enumerate(angles):
        projection, model_view = p.camera(3576.24, *pair)
        a, b = [read(shader, model_view(.5, -.8), projection, p.JOINTS if i else 0, i) for shader in programs]
        start = 0
        for field, size in fields.items():
            end = start + size
            x, y = a[:, start:end], b[:, start:end]
            assert np.array_equal(x, y, equal_nan=True), (stage, flags, pair, field, np.count_nonzero(x != y),
                                                           np.nanmax(np.abs(x-y)))
            if field == 'vary_texture_index':
                assert np.array_equal(indices, y[:, 0].view('i'))
            start = end
    bind(p.FEEDBACK, 0, 0)
    buffers = [vbo, stream, result, *extra]
    fn('glDeleteBuffers', None, I, P)(len(buffers), (U * len(buffers))(*buffers))
    fn('glDeleteVertexArrays', None, I, P)(1, C.byref(vao))
    use(0)
    for program in programs:
        fn('glDeleteProgram', None, U)(program)
    return values.size * len(angles)


def material_cases():
    for mode, (name, _) in enumerate(simple.PASSES):
        for skin in ((False, True) if mode >= 3 else (False,)):
            yield 'simple', mode, name + 'V', ('HAS_SKIN',) if skin else ()
    for mode in range(16):
        if mode & 3 == 1:
            continue
        maps = tuple(name for bit, name in ((4, 'HAS_SPECULAR_MAP'), (8, 'HAS_NORMAL_MAP')) if mode & bit)
        for skin in ((), ('HAS_SKIN',)):
            yield 'legacy', mode, 'materialV', skin + maps


def raster():
    fn('glEnable', None, U)(0x0B71)
    fn('glDepthFunc', None, U)(0x0203)
    vao, images = p.geometry(), p.maps()
    stream = simple.index_stream(vao)
    textures = [images[name] for name in ('diffuseMap', 'bumpMap', 'specularMap', 'emissiveMap')]
    pairs = writes = 0
    for family, mode, stage, flags in material_cases():
        indexed = family == 'simple' and mode >= 4
        skin = 'HAS_SKIN' in flags
        vertices = [sources(stage, flags, generated, indexed=indexed)[0] for generated in (False, True)]
        for mrt in (3, 4):
            fragment = (GENERATED / f'{family}{mode}_{mrt}.glsl').read_text(encoding='utf-8')
            programs = [p.program(stages + [(FRAGMENT, fragment)]) for stages in vertices]
            for hdr in (False, True):
                buffers = target(SHAPE, mrt, hdr)
                for batch in range(3 if indexed else 1):
                    for case in range(4 if family == 'simple' else 3):
                        samples = []
                        for program in programs:
                            if family == 'simple':
                                simple.setup(program, vao, textures, mode, skin, batch, case)
                            else:
                                p.setup(program, vao, images, mode, mrt, skin, case)
                            samples.append(capture(mrt))
                        for label, a, b in zip(('D24', 'colour'), *samples):
                            assert np.array_equal(a, b), (family, mode, flags, mrt, hdr, batch, case, label,
                                                         np.count_nonzero(a != b), np.abs(a-b).max())
                        writes += np.count_nonzero(samples[0][0] < 1)
                        pairs += 1
                release(*buffers)
            use(0)
            for program in programs:
                fn('glDeleteProgram', None, U)(program)
    fn('glDeleteBuffers', None, I, P)(1, C.byref(stream))
    assert writes > 0
    print(f'PASS {pairs} simple and legacy MRT pairs, {pairs*SHAPE[0]*SHAPE[1]:,} pixels, {writes:,} depth writes')


def atmosphere():
    # A Slang caller reads all four exported vec3 values. The linked
    # implementations are the original viewer and the production objects.
    h = g.world_helpers
    with tempfile.TemporaryDirectory() as work:
        caller = h.fragment_check(Path(work))
    vertex = g.path_for('cloudsVolCompositeV').read_text(encoding='utf-8')
    programs = []
    for generated in (False, True):
        prefix = '#define FRAGMENT_SHADER 1\n'
        if generated:
            air = h.TABLE[h.AIR + '.glsl'].read_text(encoding='utf-8')
            air = h._once(air, '#version 460\n', '#version 460\n' + prefix)
            srgb = (g.CLASS1 / 'slang/post/srgbF.glsl').read_text(encoding='utf-8')
        else:
            air = BASE + prefix + (g.CLASS1 / (h.AIR + '.glsl')).read_text(encoding='utf-8')
            srgb = BASE + (g.CLASS1 / 'environment/srgbF.glsl').read_text(encoding='utf-8')
        programs.append(p.program([(VERTEX, vertex), (FRAGMENT, caller), (FRAGMENT, air), (FRAGMENT, srgb)]))

    fn('glDisable', None, U)(0x0B71)
    vao = p.geometry()
    rng = np.random.default_rng(815)
    cloud = rng.integers(0, 256, (512, 512, 4), dtype='uint8')
    image = U()
    fn('glCreateTextures', None, U, I, P)(0x0DE1, 1, C.byref(image))
    fn('glTextureStorage2D', None, U, I, U, I, I)(image, 10, 0x822B, 512, 512)  # RG8
    fn('glTextureSubImage2D', None, U, I, I, I, I, I, U, U, P)(
        image, 0, 0, 0, 512, 512, 0x1908, 0x1401, cloud.ctypes.data)
    fn('glGenerateTextureMipmap', None, U)(image)
    fn('glBindTextureUnit', None, U, U)(5, image)
    # Keep all components at full float precision, including the direct
    # beam, so attachment quantization cannot conceal a defective shadow.
    fmt = slang_gbuffer.RGBA32F
    with patch.multiple(slang_gbuffer, RGBA8=fmt, RGBA16=fmt, RGB16F=fmt):
        buffers = target(SHAPE, 4, True)
    transform = np.eye(4, dtype='f')
    transform[0, 0], transform[1, 1] = 1/3000, 1/8400
    transform[3, :2] = .5

    def render(program, case, classic, params):
        use(program)
        p.bind_geometry(program, vao)
        fill_environment(program, case)
        p.matrix(program, 'cloud_shadow_mat', 4, transform)
        for name, value in (('cloud_shadow_map', 5), ('classic_mode', classic)):
            fn('glUniform1i', None, I, I)(p.location(program, name), value)
        for name, value in (('sky_sunlight_scale', 1.21), ('sky_ambient_scale', .86),
                            ('primary_shadow_strength', (1., .44, .12)[case])):
            fn('glUniform1f', None, I, C.c_float)(p.location(program, name), value)
        fn('glUniform3f', None, I, C.c_float, C.c_float, C.c_float)(
            p.location(program, 'ambient_color'), .28, .36, .44)
        fn('glUniform4f', None, I, *([C.c_float] * 4))(p.location(program, 'cloud_shadow_params'), *params)
        return capture(4)[1]

    pairs = 0
    for case in range(3):
        for classic in (0, 1):
            beams = []
            for params in ((0., 0., 0., 0.), (.9, 1., .1, 2.), (.9, 0., .1, 2.), (.9, 0., .1, .2)):
                a, b = [render(program, case, classic, params) for program in programs]
                assert np.array_equal(a, b), ('atmosphere', case, classic, params, np.count_nonzero(a != b),
                                               np.max(np.abs(a-b), axis=(1, 2, 3)))
                assert np.ptp(a[2, ..., 0]) > 0 and np.ptp(a[3, ..., 0]) > 0
                beams.append(a[0, ..., 0])
                pairs += 1
            assert all(not np.array_equal(a, b) for a, b in zip(beams, beams[1:]))
            assert np.ptp(beams[1]) == 0 and np.ptp(beams[2]) > 0
    release(*buffers)
    use(0)
    fn('glDeleteTextures', None, I, P)(1, C.byref(image))
    for program in programs:
        fn('glDeleteProgram', None, U)(program)
    print(f'PASS {pairs} atmospheric RGBA32F pairs, {pairs*SHAPE[0]*SHAPE[1]:,} pixels')


def compare():
    total = checks = 0
    fn('glEnable', None, U)(0x8C89)
    for stage in g.ENTRIES:
        if stage == g.MOTION:
            continue
        for flags in g.variants(stage):
            total += compare_vertices(stage, flags)
            checks += 1
            if stage == 'avatar/eyeballV':
                total += compare_vertices(stage, ('SPECULAR_CLASS3',))
                checks += 1
            if stage == 'diffuseV':
                total += compare_vertices(stage, flags, indexed=False)
                checks += 1
            if stage in ('alphaV', 'pbralphaV', 'fullbrightV', 'materialV') and not (
                    set(flags) & {'IS_HUD', 'IS_AVATAR_SKIN'}):
                total += compare_vertices(stage, flags, motion=True)
                checks += 1
    with tempfile.TemporaryDirectory() as work:
        for flags in g.variants(g.GLTF):
            if not set(flags) & {'UNLIT', 'ALPHA_BLEND'}:
                total += compare_vertices(g.GLTF, flags, clip=Path(work))
                checks += 1
    fn('glDisable', None, U)(0x8C89)
    print(f'PASS {checks} vertex pairs, {total:,} components including motion and texture index')
    raster()
    atmosphere()
    assert not fn('glGetError', U)()


if __name__ == '__main__':
    p.run(compare)
