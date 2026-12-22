# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare all viewer AA presets on GL 4.6 using the viewer's own SMAA lookup textures."""
import ctypes as C
from random import Random
import re
import struct

from renderer_post_gl import (D24, FRAGMENT, H, I, N, ORIGINAL, P, RGBA32F,
                              U, VERTEX, W, check, draw, fn, framebuffer, geometry,
                              image, interface, program, run, source)
from shaders import post_aa as aa


SAMPLERS = {'CAS': ('diffuseRect',), 'fxaa': ('diffuseMap', 'depthMap'),
            'SMAAEdgeDetect': ('diffuseRect',),
            'SMAABlendWeights': ('edgesTex', 'areaTex', 'searchTex'),
            'SMAANeighborhoodBlend': ('diffuseRect', 'blendTex')}


def aa_source(stage, extension, generated, flags):
    flags = dict(flags, **{'VERTEX_SHADER' if extension == 'V' else 'FRAGMENT_SHADER': 1})
    if generated:
        body = (aa.OUTPUT / (stage + '.glsl')).read_text(encoding='utf-8')
        return aa.specialize(body, flags)
    body = (ORIGINAL / (stage + '.glsl')).read_text(encoding='utf-8')
    return '#version 420\n' + ''.join(f'#define {k} {v}\n' for k, v in flags.items()) + body


def pair(name, flags):
    shaders = []
    for generated in (False, True):
        pieces = []
        if name in aa.PASSES:
            for kind, extension in ((VERTEX, 'V'), (FRAGMENT, 'F')):
                pieces.append((kind, aa_source(name + extension, extension, generated, flags)))
                pieces.append((kind, aa_source('SMAA', extension, generated, flags)))
        else:
            pieces += [(VERTEX, source('postDeferredV' if name == 'fxaa' else 'postDeferredNoTCV', generated)),
                       (FRAGMENT, aa_source(name + 'F', 'F', generated, flags))]
        pieces.append((FRAGMENT, source('srgbF', generated)))
        shaders.append(program(pieces))
    a, b = map(interface, shaders)
    assert a == b, (name, flags, a.items() ^ b.items())
    return shaders


def filter_image(handle, linear=True):
    param = fn('glTextureParameteri', None, U, U, I)
    for field in (0x2800, 0x2801):
        param(handle, field, 0x2601 if linear else 0x2600)
    for field in (0x2802, 0x2803):
        param(handle, field, 0x812F)
    return handle


def lookup(name, width, height, count):
    src = aa.SOURCE.parent / ('SMAA' + name + 'Tex.h')
    data = bytes(int(x, 16) for x in re.findall(r'0x[0-9a-fA-F]{2}', src.read_text(encoding='utf-8')))
    assert len(data) == width * height * count
    handle = image(0x822B if count == 2 else 0x8229, size=(width, height))
    fn('glTextureSubImage2D', None, U, I, I, I, I, I, U, U, P)(
        handle, 0, 0, 0, width, height, 0x8227 if count == 2 else 0x1903, 0x1401, C.c_char_p(data))
    return filter_image(handle)


def cas(shader, sharpness):
    fn('glUseProgram', None, U)(shader)
    for name, value in ((b'cas_param_0', (1, 1, 0, 0)), (b'cas_param_1', (-1 / (8 - 3*sharpness), 0, 0, 0))):
        loc = fn('glGetUniformLocation', I, U, C.c_char_p)(shader, name)
        arg = struct.unpack('=4I', struct.pack('=4f', *value))
        fn('glUniform4uiv', None, I, I, P)(loc, 1, (U * 4)(*arg))


def scene(seed):
    rng = Random(774)
    pixels = []
    for y in range(H):
        for x in range(W):
            if seed == 0:
                # Shallow, vertical and diagonal edges, corners and long runs.
                ramp = int(x > 5 + y * .21) + int(x > y + 22) + int(x + y > 115)
                cross = int(y > x * .25 + 16) + int(y > 49)
                rgb = (ramp * .27, cross * .35, ((x // 23) ^ (y // 14)) * .13)
            elif seed == 1:
                rgb = (rng.random(), rng.random(), rng.random())
            else:
                # Threshold and nearly uniform regions.
                k = (.0, .03, .05, .1, .15, .16, .79)[(x // 3 + y // 2) % 7]
                rgb = (k, k, k)
            pixels.extend((*rgb, .299 * rgb[0] + .587 * rgb[1] + .114 * rgb[2]))
    return image(RGBA32F, pixels)


def compare():
    version = fn('glGetString', C.c_char_p, U)
    print(version(0x1F02).decode(), version(0x1F01).decode(), flush=True)
    assert version(0x1F02).startswith(b'4.6')
    fn('glViewport', None, I, I, I, I)(0, 0, W, H)
    vao, vbo = geometry()
    target = framebuffer([image(RGBA32F)], image(D24))
    depth = image(D24, [i / N for i in range(N)])
    area, search = lookup('Area', 160, 560, 2), lookup('Search', 64, 16, 1)
    scenes = [scene(i) for i in range(3)]
    def chain(handle):
        edge = filter_image(image(0x8058))
        weights = filter_image(image(0x8058))
        return (dict(diffuseMap=handle, diffuseRect=handle, depthMap=depth,
                     edgesTex=edge, blendTex=weights, areaTex=area, searchTex=search),
                {'SMAAEdgeDetect': framebuffer([edge]), 'SMAABlendWeights': framebuffer([weights])})
    inputs = [(chain(handle), chain(handle)) for handle in scenes]
    comparisons = 0
    seen = {name: set() for name in ('CAS', 'fxaa', *aa.PASSES)}
    for name, flags in aa.cases():
        shaders = pair(name, flags)
        for seed, chains in enumerate(inputs):
            filter_image(scenes[seed], name != 'CAS')
            params = dict(SMAA_RT_METRICS=(1/W, 1/H, W, H), tc_scale=((1., 1.) if seed != 1 else (.75, .8)),
                          rcp_screen_res=(1/W, 1/H), out_screen_res=(W, H), gamma=1.3)
            if name == 'CAS':
                for shader in shaders:
                    cas(shader, seed * .5)
            outputs = []
            for p, (textures, intermediate) in zip(shaders, chains):
                samples = {key: textures[key] for key in SAMPLERS[name]}
                outputs.append(draw(p, vao, target, samples, params))
                # Each path consumes its own normalized edge and weight images.
                if name in intermediate:
                    draw(p, vao, intermediate[name], samples, params, capture=False)
            check(*outputs, (name, flags, seed))
            seen[name].add(outputs[0][0])
            comparisons += 1
        for p in shaders:
            fn('glDeleteProgram', None, U)(p)
    assert all(len(results) > len(scenes) for results in seen.values()), {k: len(v) for k, v in seen.items()}
    print(f'PASS {comparisons} draw pairs and {N * comparisons} pixels including D24')


if __name__ == '__main__':
    run(compare)
