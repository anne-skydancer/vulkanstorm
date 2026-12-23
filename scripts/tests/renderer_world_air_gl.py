# SPDX-License-Identifier: GPL-3.0-or-later
"""Pair sky, cloud and water Slang outputs with the original GL programs on Windows."""
import ctypes as C
from hashlib import sha256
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

BASE = ('#version 420\n#define FRAGMENT_SHADER 1\n#define GBUFFER_FLAG_SKIP_ATMOS 0.0\n'
        '#define GBUFFER_FLAG_HAS_HDRI 1.0\n')


# Original M5 colour and density controls at 4d99fb833b3. The pre-M5
# fallback in the viewer intentionally retains the earlier cloud model.
# Only these inputs use the frozen M5 source. No generated program is
# compared with itself, even when running from a shallow checkout.
M5 = {
    'deferred/cloudsVolFuncsF': 'cbd4147f4ac99d83ae314487007078ad5ea1ce495e14ae4f65c51f392e781494',
    'deferred/cloudsVolWeatherF': 'c8b6bc4b55ee9378b2696a46cfd606e52096822b81a743c3f2807a4104acad15',
    'windlight/atmosphericsFuncs': '546d092962c95406c87bea07d30db68a3c87ae8f9cb4c76ff833382524ffbe49',
}


def original(key, flags=()):
    if key in M5:
        path = Path(__file__).parent / 'fixtures' / 'llrender-m5' / (key + '.glsl')
        assert sha256(path.read_text(encoding='utf-8').encode()).hexdigest() == M5[key], path
    elif key.startswith('class') or key.startswith('../class'):
        path = air.CLASS1.parent / (key.removeprefix('../') + '.glsl')
    else:
        path, = air.CLASS1.parent.glob('class*/' + key + '.glsl')
    return BASE + ''.join('#define ' + flag + ' 1\n' for flag in flags) + path.read_text(encoding='utf-8')


def candidate(name, flags=()):
    return air.specialize((air.OUTPUT / (name + '.glsl')).read_text(encoding='utf-8'), flags)


def fragment_object(name, generated):
    if generated:
        if name in air.UNITS or name == air.VOLUME:
            return candidate(air.LOGICAL[name])
        routed = {'environment/srgbF': 'post/srgbF', 'deferred/deferredUtil': 'gbuffer_light/deferredUtil',
                  'deferred/globalF': 'gbuffer_light/globalF', 'windlight/atmosphericsFuncs': 'world/atmosphericsFuncs',
                  '../class2/deferred/reflectionProbeF': 'gbuffer_light/reflectionProbe2'}
        if name in routed:
            source = (air.CLASS1 / 'slang' / (routed[name] + '.glsl')).read_text(encoding='utf-8')
            return air.specialize(source, ('FRAGMENT_SHADER',))
    flags = ('SUN_SHADOW',) if name == 'deferred/shadowUtil' else ()
    return original(name, flags)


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
                fullscreen = ('cloudShadowMapF', 'cloudsVolReconF', 'cloudsVolWeatherF',
                              'cloudsVolTraceF', 'cloudShadowVolF')
                if stage == 'cloudsVolTraceF' and 'CLOUDS_VOL_STILL' in flags:
                    vertex = world.sources('cloudsVolCompositeV', flags, generated)[0]
                elif stage in fullscreen:
                    vertex = [(VERTEX, ('#version 420\n' if not generated else '') +
                              (air.CLASS1 / ('slang/post' if generated else 'deferred') /
                               'postDeferredNoTCV.glsl').read_text(encoding='utf-8'))]
                elif stage == 'hazeF':
                    vertex = [(VERTEX, ('' if generated else '#version 420\n') +
                               (air.CLASS1 / ('slang/gbuffer_light/softenLightV.glsl' if generated else
                                              '../class2/deferred/softenLightV.glsl')).read_text(encoding='utf-8')),
                              (VERTEX, ('' if generated else '#version 420\n') +
                               (air.CLASS1 / ('slang/world/atmosphericsVarsV.glsl' if generated else
                                              'windlight/atmosphericsVarsV.glsl')).read_text(encoding='utf-8'))]
                elif stage in ('waterF', 'underWaterF', 'waterFallbackF'):
                    vertex = world.sources('environment/waterV', flags, generated)[0]
                else:
                    vertex = world.sources(stage[:-1] + 'V', flags, generated)[0]
                key = air.PATHS.get(stage, 'deferred/' + stage)
                fragments = [candidate(stage, flags) if generated else original(key, flags)]
                fragments += [fragment_object(name, generated) for name in air.dependencies(stage, flags)]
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
                       ('cloud_vol_trace', trace), ('cloud_vol_tdepth', trace), ('normalMap', full),
                       ('exclusionTex', SHAPE), ('screenTex', SHAPE), ('bumpMap', SHAPE), ('bumpMap2', SHAPE),
                       ('cloud_vol_weather', (128, 128)), ('cloud_vol_curl', (64, 64))):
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
        if name in ('bumpMap', 'bumpMap2'):
            values[..., 2] = .7 + .25 * values[..., 2]
        if name == 'normalMap':
            values[..., :2] = values[..., :2] * .47 + .22
        if name == 'exclusionTex':
            values[:, SHAPE[0]//3:, 0] = 1.
        if name in ('cloud_vol_history', 'cloud_vol_trace'):
            values[::5, ::3, 3] = -1.
        image = texture(RGBA32F, size, levels=9 if smooth else 1, pixels=values.ctypes.data)
        if name.startswith('cloud_noise'):
            for axis in (0x2802, 0x2803):
                fn('glTextureParameteri', None, U, U, I)(image, axis, 0x2901)
        images[name] = image
    for name, kind, layers in (('cloud_vol_base', 0x806F, 16), ('environmentMap', 0x8513, 6),
                                ('cloud_vol_erosion', 0x806F, 16)):
        handle = U()
        fn('glCreateTextures', None, U, I, P)(kind, 1, C.byref(handle))
        if layers == 6:
            fn('glTextureStorage2D', None, U, I, U, I, I)(handle, 1, RGBA32F, 16, 16)
        else:
            fn('glTextureStorage3D', None, U, I, U, I, I, I)(handle, 1, RGBA32F, 16, 16, layers)
        data = rng.random((layers, 16, 16, 4), dtype='f')
        fn('glTextureSubImage3D', None, U, I, I, I, I, I, I, I, U, U, P)(
            handle, 0, 0, 0, 0, 16, 16, layers, gb.RGBA, gb.FLOAT, data.ctypes.data)
        images[name] = handle.value
    for i in range(4):
        shadow = rng.random((64, 64), dtype='f')
        tex = texture(gb.D24, (64, 64), pixels=shadow.ctypes.data)
        fn('glTextureParameteri', None, U, U, I)(tex, 0x884C, 0x884E)
        images[f'shadowMap{i}'] = tex
    for name in ('rainbow_map', 'halo_map', 'domeEnvironment'):
        values = rng.random((128, 256, 4), dtype='f')
        images[name] = texture(RGBA32F, (256, 128), pixels=values.ctypes.data)
    # One zenith star in each cell overlapping the face's origin. The
    # test quad crosses those boundaries, including the exact center.
    cells = np.zeros((55 * 64, 4), 'f')
    stars = np.zeros((1024, 4), 'f')
    for index, cell in enumerate(4*24*24 + y*24 + x for y in (11, 12) for x in (11, 12)):
        cells[cell+1:, 0] += 1
        stars[2*index] = (0., 0., 1., 1.65)
        stars[2*index+1] = (1., .48, .17, 1.3)
    images['night_sky_cells'] = texture(RGBA32F, (64, 55), pixels=cells.ctypes.data)
    images['night_sky_stars'] = texture(RGBA32F, (1024, 1), pixels=stars.ctypes.data)
    galaxy = rng.integers(0, 1 << 24, size=(512, 2048), dtype='uint32')
    images['night_sky_milky_way'] = texture(0x8236, (2048, 512))  # R32UI
    fn('glTextureSubImage2D', None, U, I, I, I, I, I, U, U, P)(
        images['night_sky_milky_way'], 0, 0, 0, 2048, 512, 0x8D94, 0x1405, galaxy.ctypes.data)
    return images


def setup(shader, vao, images, case, stage, flags):
    use(shader)
    p.bind_geometry(shader, vao)
    world.fill_environment(shader, case % 3)

    def loc(name):
        return fn('glGetUniformLocation', I, U, C.c_char_p)(shader, name.encode())

    unit = 0
    for name, image in images.items():
        if stage == 'skyF' and name == 'environmentMap':
            continue
        if name == 'domeEnvironment':
            if stage != 'skyF':
                continue
            name = 'environmentMap'
        if loc(name) < 0:
            continue
        fn('glUniform1i', None, I, I)(loc(name), unit)
        fn('glBindTextureUnit', None, U, U)(unit, image)
        unit += 1
        smooth = bool(case and name != 'night_sky_milky_way')
        filt = gb.LINEAR if smooth else gb.NEAREST
        param = fn('glTextureParameteri', None, U, U, I)
        param(image, 0x2800, filt)
        param(image, 0x2801, gb.TRILINEAR if case == 2 and smooth else filt)
    for name in ('modelview_projection_matrix', 'texture_matrix0', 'cv_inv_vp', 'cv_prev_vp', 'modelview_matrix',
                 'env_mat', 'normal_matrix', 'inv_proj'):
        if loc(name) >= 0:
            if name in ('env_mat', 'normal_matrix'):
                p.matrix(shader, name, 3, np.eye(3, dtype='f'))
                continue
            m = np.eye(4, dtype='f')
            if name == 'cv_prev_vp':
                m[3, :2] = .011, -.029
                m[3, 3] = .74 if case < 3 else -.02
            if name == 'modelview_matrix':
                m[3, :3] = 1.2, 1.5, -12.2
            if name == 'inv_proj':
                m[:3, :3] *= 19.1
                m[3, 2] = -12.7
            p.matrix(shader, name, 4, m)
    if loc('shadow_matrix') >= 0:
        matrices = np.tile(np.eye(4, dtype='f'), (4, 1, 1))
        matrices[:, :3, :3] *= .031
        matrices[:, 3, :3] = .51, .42, .88
        p.matrix(shader, 'shadow_matrix', 4, matrices, 4)
    if stage in ('cloudsVolTraceF', 'cloudShadowVolF'):
        fn('glUniform1i', None, I, I)(loc('classic_mode'), int(case == 1))
        for field, layers in {
            'cv_layer': ((.26, 1.16, .79, 1.3), (2.1, 2.45, .26, 1.), (3.4, 3.91, .07, 1.)),
            'cv_shape': ((3.9, .22, .08, .68), (2.2, .45, .6, .82), (.7, .65, .12, .43)),
            'cv_noise': ((.06, .12, 1., 30.), (.73, .1, 1., 22.), (.13, .8, 2.9, 15.)),
            'cv_place': ((-.06, .23, .6, 0), (.28, .17, .41, 1), (.6, .72, .12, 2)),
            'cv_march': ((6, 2, 12, 0), (5, 1, 9, .45), (3, 1, 6, 0)),
        }.items():
            values = np.asarray(layers, 'f')
            fn('glUniform4fv', None, I, I, P)(loc(field), 3, values.ctypes.data)
    if stage == 'skyF':
        axes = np.eye(3, dtype='f')
        fn('glUniform3fv', None, I, I, P)(loc('night_sky_axes'), 3, axes.ctypes.data)
    live = stage == 'cloudsVolTraceF' and not flags
    still = stage == 'cloudsVolTraceF' and flags
    sizes = tuple(x * 2 if live else x for x in SHAPE)
    for name, value in {
        'sky_hdr_scale': 1.2, 'waterFogDensity': .85, 'waterFogKS': .21,
        'moon_brightness': 1.79, 'custom_alpha': .46, 'cloud_variance': .067,
        'blend_factor': .173, 'ctm_altitude_blend': .86,
        'cloud_scale': 0.0005 if case == 3 else .73,
        'sky_sunlight_scale': 1.3, 'sky_ambient_scale': .86, 'refScale': .13, 'blurMultiplier': .34,
        'fresnelScale': .91, 'fresnelOffset': .38, 'primary_shadow_strength': .83,
        'mirror_flag': float(case == 1), 'shadow_bias': .001, 'shadow_offset': .02,
        'hdri_split_screen': .37, 'droplet_radius': 17., 'moon_halo_weight': (0., .51, .79, .29)[case],
        'moisture_level': .19 if case < 2 else 0., 'ice_level': .18 if case < 2 else 0.,
    }.items():
        fn('glUniform1f', None, I, C.c_float)(loc(name), value)
    for name, value in {
        'moon_dir': (-.21, .5, (.18, 0., -.4, .72)[case]),
        'waterPlane': (.37, .1, .84, (-4.2, .38, 0., 1.21)[case]),
        'waterFogColor': (.29, .41, .85, .5), 'ambient_color': (.13, .32, .26),
        'camPosLocal': (0., (2., .6, -2., -14.)[case], 0.) if stage == 'skyF' else (.06, 2., .11),
        'night_sky_params': (0. if case < 2 else 3.2, 1.5, 394.1, 0.),
        'cloud_pos_density1': (.05, -.13, .89),
        'cloud_pos_density2': (.14, .24, .26), 'ctm_tc0': (.1, .3), 'ctm_tc_span': (-.77, .97),
        'ctm_optics': (2.31, .49, .15, .043), 'cv_delta': (.02, -.35, .29, float(case >= 2)),
        'cv_frame': (case, 71., 53., 1 + case % 2) if still else (case, float(case != 0), 0., 0.),
        'cv_sizes': (*[x * 2 - 1 for x in sizes], *sizes),
        'cv_map': (2., .8, -.6, 1 + case % 3), 'cv_gain': (.67, 1.6, 0., 0.),
        'cv_light': (.48, .8, -.36, 0.), 'cvs_map': (-2.4, -1.7, 4.7, 0.),
        'cvs_light': (.48, .8 if case != 2 else .02, -.36, 0.),
        'cvw_sky': (.4, .71, .052, 6.), 'cvw_density1': (.27, -.14, SHAPE[0], -.93),
        'cvw_density2': (.51, -.7, .33, .77), 'cvw_cover': (.42, .64, .29, .45),
        'cvw_growth': (.41, .29, .017, 5.), 'cvw_mean': (.52, .47, .5, 0.),
        'waterFogColorLinear': (.12, .17, .46), 'specular': (.54, .61, .8), 'normScale': (1., .9, .74),
        'screen_res': SHAPE, 'clipPlane': (1., 0., 0., -1.3), 'shadow_clip': (6., 12., 20., 38.),
        'shadow_res': (64., 64.),
    }.items():
        data = np.asarray(value, 'f')
        fn(f'glUniform{len(value)}fv', None, I, I, P)(loc(name), 1, data.ctypes.data)
    if stage == 'skyF' and case >= 2:
        for name in ('moonlight_color', 'sunlight_color', 'ambient_color'):
            fn('glUniform3f', None, I, *([C.c_float] * 3))(loc(name), .005, .008, .015)


def compare():
    fn('glEnable', None, U)(0x0B71)
    fn('glDepthFunc', None, U)(0x0203)
    vao = p.geometry()
    images = textures()
    pairs = 0
    for stage in ['lighting', *air.STAGES]:
        for flags in air.FLAGS.get(stage, ((),)):
            count = 4 if stage == 'lighting' or 'HAS_EMISSIVE' in flags else (3 if stage in air.SKY else 1)
            if stage == 'cloudsVolTraceF' and not flags:
                count = 2
            programs = links(stage, flags)
            with patch.multiple(gb, RGBA8=RGBA32F, RGBA16=RGBA32F, RGB16F=RGBA32F):
                buffers = gb.target(SHAPE, count, True)
            for case in range(4):
                samples = []
                for program in programs:
                    setup(program, vao, images, case, stage, flags)
                    samples.append(gb.capture(count))
                for label, x, y in zip(('D24', 'RGBA32F'), *samples):
                    assert np.array_equal(x, y), (stage, flags, case, label, np.count_nonzero(x != y),
                                                  np.max(np.abs(x-y)))
                if stage == 'cloudsVolReconF':
                    assert np.min(samples[0][1][0, :, :, 3]) < 0 and np.max(samples[0][1][0, :, :, 3]) > 0
                if stage == 'cloudsVolTraceF':
                    coverage = samples[0][1][0, :, :, 3]
                    assert np.count_nonzero((coverage > 0) & (coverage < 1)) > 100
                    if not flags:
                        assert np.min(coverage) < 0 and np.max(samples[0][1][1]) > 0
                if stage == 'cloudShadowVolF':
                    assert np.ptp(samples[0][1][0, :, :, 0]) > .05
                if stage == 'moonF' and not case:
                    assert 0 < np.count_nonzero(samples[0][0] < 1) < np.prod(SHAPE)
                if stage == 'skyF' and case >= 2:
                    hdr = samples[0][1][2, :, :, 3]
                    assert bool(np.count_nonzero(hdr)) == ('HAS_HDRI' in flags)
                    assert np.max(samples[0][1][-1 if count == 4 else 0, :, :, 0]) > 1.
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
