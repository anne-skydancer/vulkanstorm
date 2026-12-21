# SPDX-License-Identifier: GPL-3.0-or-later
"""Pair sky, cloud and water Slang outputs with the original GL programs on Windows."""
import ctypes as C
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch

import numpy as np

import renderer_world_geometry_gl as world
from renderer_world_geometry_gl import I, U, P, VERTEX, FRAGMENT, p, SHAPE, fn, use
import slang_gbuffer as gb
from slang_copy import texture, RGBA32F

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from shaders import world_air as air

BASE = '#version 420\n#define FRAGMENT_SHADER 1\n#define GBUFFER_FLAG_SKIP_ATMOS 0.0\n'


def original(key, flags=()):
    return BASE + ''.join('#define ' + flag + ' 1\n' for flag in flags) + (
        air.CLASS1 / (key + '.glsl')).read_text(encoding='utf-8')


def candidate(name, flags=()):
    return air.specialize((air.OUTPUT / (name + '.glsl')).read_text(encoding='utf-8'), flags)


def links(stage, flags):
    pair = []
    with tempfile.TemporaryDirectory() as work:
        for generated in (False, True):
            if stage == 'lighting':
                vertex = [(VERTEX, air.check_vertex(Path(work)))]
                _, caller = air.libraries(Path(work))
                fragments = [caller] + [candidate(air.LOGICAL[key]) if generated else original(key)
                                        for key in air.UNITS]
                fragments.append((air.CLASS1 / 'slang/post/srgbF.glsl').read_text(encoding='utf-8')
                                 if generated else original('environment/srgbF'))
            else:
                fullscreen = ('cloudShadowMapF', 'cloudsVolReconF')
                if stage in fullscreen:
                    vertex = [(VERTEX, ('#version 420\n' if not generated else '') +
                              (air.CLASS1 / ('slang/post' if generated else 'deferred') /
                               'postDeferredNoTCV.glsl').read_text(encoding='utf-8'))]
                else:
                    vertex = world.sources(stage[:-1] + 'V', flags, generated)[0]
                fragments = [candidate(stage, flags) if generated else original('deferred/' + stage, flags)]
            pair.append(p.program(vertex + [(FRAGMENT, f) for f in fragments]))
    return pair


def textures():
    rng = np.random.default_rng(108)
    images = {}
    full = tuple(x * 2 - 1 for x in SHAPE)
    trace = tuple((x + 1) // 2 for x in SHAPE)
    for name, size in (('diffuseMap', (256, 256)), ('altDiffuseMap', (256, 256)),
                       ('cloud_noise_texture', (256, 256)), ('cloud_noise_texture_next', (256, 256)),
                       ('depthMap', full), ('cloud_vol_history', SHAPE),
                       ('cloud_vol_trace', trace), ('cloud_vol_tdepth', trace)):
        values = rng.random((*size[::-1], 4), dtype='f')
        smooth = name in ('diffuseMap', 'altDiffuseMap', 'cloud_noise_texture', 'cloud_noise_texture_next')
        if name == 'depthMap':
            values[..., 0] = .42
            values[:, size[0] // 2:, 0] = 1.
            values[::15, ::11, 0] = 1.
        if name == 'diffuseMap':
            values[:, ::4, 3] = 0
            values[:, 1::4, 3] = 2/255
            values[:, 2::4, 3] = 3/255
        if name in ('cloud_vol_history', 'cloud_vol_trace'):
            values[::5, ::3, 3] = -1.
        image = texture(RGBA32F, size, levels=9 if smooth else 1, pixels=values.ctypes.data)
        if name.startswith('cloud_noise'):
            for axis in (0x2802, 0x2803):
                fn('glTextureParameteri', None, U, U, I)(image, axis, 0x2901)
        images[name] = image
    return images


def setup(shader, vao, images, case):
    use(shader)
    p.bind_geometry(shader, vao)
    world.fill_environment(shader, case % 3)

    def loc(name):
        return fn('glGetUniformLocation', I, U, C.c_char_p)(shader, name.encode())

    for unit, (name, image) in enumerate(images.items()):
        if loc(name) < 0:
            continue
        fn('glUniform1i', None, I, I)(loc(name), unit)
        fn('glBindTextureUnit', None, U, U)(unit, image)
        filt = gb.LINEAR if case else gb.NEAREST
        param = fn('glTextureParameteri', None, U, U, I)
        param(image, 0x2800, filt)
        param(image, 0x2801, gb.TRILINEAR if case == 2 else filt)
    for name in ('modelview_projection_matrix', 'texture_matrix0', 'cv_inv_vp', 'cv_prev_vp'):
        if loc(name) >= 0:
            m = np.eye(4, dtype='f')
            if name == 'cv_prev_vp':
                m[3, :2] = .011, -.029
                m[3, 3] = .74 if case < 3 else -.02
            p.matrix(shader, name, 4, m)
    for name, value in {
        'sky_hdr_scale': 1.2, 'waterFogDensity': .85, 'waterFogKS': .21,
        'moon_brightness': 1.79, 'custom_alpha': .46, 'cloud_variance': .067,
        'blend_factor': .173, 'ctm_altitude_blend': .86,
        'cloud_scale': 0.0005 if case == 3 else .73,
    }.items():
        fn('glUniform1f', None, I, C.c_float)(loc(name), value)
    for name, value in {
        'moon_dir': (-.21, .5, (.18, 0., -.4, .72)[case]),
        'waterPlane': (.37, .1, .84, (-4.2, .38, 0., 1.21)[case]),
        'waterFogColor': (.29, .41, .85, .5), 'ambient_color': (.13, .32, .26),
        'camPosLocal': (.06, 2., .11), 'cloud_pos_density1': (.05, -.13, .89),
        'cloud_pos_density2': (.14, .24, .26), 'ctm_tc0': (.1, .3), 'ctm_tc_span': (-.77, .97),
        'ctm_optics': (2.31, .49, .15, .043), 'cv_delta': (.02, -.35, .29, float(case >= 2)),
        'cv_frame': (case, float(case != 0), 0., 0.),
        'cv_sizes': (*[x * 2 - 1 for x in SHAPE], *SHAPE),
    }.items():
        data = np.asarray(value, 'f')
        fn(f'glUniform{len(value)}fv', None, I, I, P)(loc(name), 1, data.ctypes.data)


def compare():
    fn('glEnable', None, U)(0x0B71)
    fn('glDepthFunc', None, U)(0x0203)
    vao = p.geometry()
    images = textures()
    pairs = 0
    for stage in ['lighting', *air.STAGES]:
        for flags in air.FLAGS.get(stage, ((),)):
            count = 4 if stage == 'lighting' or 'HAS_EMISSIVE' in flags else (3 if stage in air.FLAGS else 1)
            programs = links(stage, flags)
            with patch.multiple(gb, RGBA8=RGBA32F, RGBA16=RGBA32F, RGB16F=RGBA32F):
                buffers = gb.target(SHAPE, count, True)
            for case in range(4):
                samples = []
                for program in programs:
                    setup(program, vao, images, case)
                    samples.append(gb.capture(count))
                for label, x, y in zip(('D24', 'RGBA32F'), *samples):
                    assert np.array_equal(x, y), (stage, flags, case, label, np.count_nonzero(x != y),
                                                  np.max(np.abs(x-y)))
                if stage == 'cloudsVolReconF':
                    assert np.min(samples[0][1][0, :, :, 3]) < 0 and np.max(samples[0][1][0, :, :, 3]) > 0
                if stage == 'moonF' and not case:
                    assert 0 < np.count_nonzero(samples[0][0] < 1) < np.prod(SHAPE)
                pairs += 1
            gb.release(*buffers)
            use(0)
            for program in programs:
                fn('glDeleteProgram', None, U)(program)
            print('PASS', stage, flags)
    fn('glDeleteTextures', None, I, P)(len(images), (U * len(images))(*images.values()))
    assert not fn('glGetError', U)()
    print(f'PASS {pairs} air raster pairs, {pairs * np.prod(SHAPE):,} pixels')


if __name__ == '__main__':
    p.run(compare)
