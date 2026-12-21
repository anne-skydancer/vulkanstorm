# SPDX-License-Identifier: GPL-3.0-or-later
"""Rasterize the shipped tint writers and read the actual 512-wide packet filter.

Windows, NumPy and the same WGL harness as the other Slang GL tests.
The atlas origin is deliberately nonzero. No compute or viewer debug mode.
"""
import ctypes as C
from pathlib import Path
import sys

import numpy as np
from point_shadow_receivers import reconstruction

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'perf'))
from slang_gbuffer import (I, P, F, S, U, ATTACHMENT, FRAMEBUFFER, VERTEX, FRAGMENT,
                           ROOT, RGBA, RGBA32F, FLOAT, fn, program, use, location, run)
from slang_copy import texture

DEPTH, D32F, SSBO, DEPTH_TEST = 0x8d00, 0x8cac, 0x90d2, 0x0b71
R32UI, RED_INT, UINT = 0x8236, 0x8d94, 0x1405
ORIGIN, SIDE, ATLAS, N = (73, 147), 512, 1024, 512
SLOTS, BUCKETS, HITS = 2048, 6144, 1 << 22
BASE = SLOTS + SLOTS * BUCKETS
SIZE = BASE + HITS * 4
TAG = SLOTS + 1
VS = """#version 460
uniform float z;
uniform vec4 sheet;
out vec2 vary_texcoord0;
out vec4 vertex_color;
flat out int lampOffset;
void main()
{
    lampOffset = 0;
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p*2-1, 2*z-1, 1);
    vertex_color = sheet;
    vary_texcoord0 = p;
}
"""
LOOKUP = """
uniform sampler2D diffuseMap;
vec4 diffuseLookup(vec2 uv) { return texture(diffuseMap, uv); }
"""
QUERY = """
uniform float depth;
uniform int slot;
uniform vec3 receiverPlane;
void main()
{
    vec2 uv = gl_FragCoord.xy / 512.;
    result = vec4(stSpotFilterTile(uint(slot), vec4(73,147,512,1./1024.),
        vec3(uv,depth),receiverPlane.xy,0.,receiverPlane.z,vec2(0),vec2(12)),1);
}
"""


def source(name):
    return (ROOT / 'deferred' / (name + '.glsl')).read_text(encoding='utf-8')


def receiver():
    # Link the complete receiver. Its helpers and constants may be reordered
    # by Slang, but the public filter ABI stays the same.
    return reconstruction() + source('packetLampF') + QUERY


def target(tex, attachment):
    fb = U()
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(fb))
    fn('glNamedFramebufferTexture', None, U, U, U, I)(fb, attachment, tex, 0)
    for op in ('Draw', 'Read'):
        fn('glNamedFramebuffer' + op + 'Buffer', None, U, U)(fb, 0 if attachment == DEPTH else attachment)
    assert fn('glCheckNamedFramebufferStatus', U, U, U)(fb, FRAMEBUFFER) == 0x8cd5
    return fb.value


def transmission(sheet, pbr=False, texture_rgb=(1., 1., 1.)):
    r, g, b, a = sheet
    c = np.array(texture_rgb) * (1 if pbr else np.array([r, g, b]))
    linear = np.where(c <= .04045, c/12.92, ((c+.055)/1.055)**2.4)
    if pbr:
        linear *= [r, g, b]
    density = (1 - linear) * 2.4 + .35
    x = np.clip((a - .80) / .15, 0, 1)
    return np.round(np.exp(-a * density) * (1 - x*x*(3-2*x)) * 1023) / 1023


def check():
    writers = [program([(VERTEX, VS), (FRAGMENT, '#version 460\n' + prefix + source(name))])
               for name, prefix in [('tintMaskF', LOOKUP), ('tintPBRF', '')]]
    sample = program([(VERTEX, VS), (FRAGMENT, receiver())])
    use(sample)
    # A compile-time zero slope and texel depth let Mesa fold away the
    # entire grid-dependent bias branch, including lampData[8].
    plane = location(sample, 'receiverPlane')
    fn('glUniform3f', None, I, F, F, F)(plane, 0., 0., 0.)
    fn('glUniform4f', None, I, F, F, F, F)(location(sample, 'lampData[8]'), -1, -1, -1, -1)
    depth = texture(D32F, (ATLAS, ATLAS))
    result = texture(RGBA32F, (N, N))
    white = texture(RGBA32F, (1, 1), pixels=(F * 4)(1, 1, 1, 1))
    for key in (0x2800, 0x2801):
        fn('glTextureParameteri', None, U, U, I)(depth, key, 0x2600)
    write, read = target(depth, DEPTH), target(result, ATTACHMENT)
    vao, heap = U(), U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glBindVertexArray', None, U)(vao)
    fn('glCreateBuffers', None, I, P)(1, C.byref(heap))
    fn('glNamedBufferStorage', None, U, S, P, U)(heap, SIZE * 4, None, 0x100)
    fn('glBindBufferBase', None, U, U, U)(SSBO, 6, heap)
    viewport = fn('glViewport', None, I, I, I, I)
    scissor = fn('glScissor', None, I, I, I, I)
    bind = fn('glBindFramebuffer', None, U, U)
    unit = fn('glBindTextureUnit', None, U, U)
    draw = fn('glDrawArrays', None, U, I, I)
    enable, disable = (fn('gl' + op, None, U) for op in ('Enable', 'Disable'))
    uniform = fn('glUniform1f', None, I, F)
    barrier = fn('glMemoryBarrier', None, U)
    error = fn('glGetError', U)
    clear = fn('glClearNamedBufferSubData', None, U, U, S, S, U, U, P)

    def start(full=False):
        barrier(0x2200)
        clear(heap, R32UI, 0, SIZE * 4, RED_INT, UINT, C.byref(U(0)))
        clear(heap, R32UI, 4, 4, RED_INT, UINT, C.byref(U(TAG)))
        if full:
            clear(heap, R32UI, BASE * 4, HITS * 16, RED_INT, UINT, C.byref(U(TAG)))
        fn('glClearTexImage', None, U, I, U, U, P)(depth, 0, 0x1902, FLOAT, C.byref(F(1)))
        assert error() == 0

    def layer(z, rgba, pbr=False, box=(0, 0, N, N), minimum=0):
        bind(FRAMEBUFFER, write)
        unit(0, white)
        viewport(*ORIGIN, SIDE, SIDE)
        enable(DEPTH_TEST)
        enable(0xc11)
        x, y, w, h = box
        scissor(ORIGIN[0]+x, ORIGIN[1]+y, w, h)
        prog = writers[pbr]
        use(prog)
        uniform(location(prog, 'z'), z)
        fn('glUniform4f', None, I, F, F, F, F)(location(prog, 'sheet'), *rgba)
        fn('glUniform3f', None, I, F, F, F)(location(prog, 'tintFace'), 1, *ORIGIN)
        if not pbr:
            uniform(location(prog, 'minimum_alpha'), minimum)
        draw(4, 0, 3)
        disable(0xc11)

    def view(z, slot=1):
        barrier(0x2200)
        bind(FRAMEBUFFER, read)
        unit(0, depth)
        viewport(0, 0, N, N)
        disable(DEPTH_TEST)
        use(sample)
        uniform(location(sample, 'z'), .5)
        uniform(location(sample, 'depth'), z)
        fn('glUniform1i', None, I, I)(location(sample, 'slot'), slot)
        draw(4, 0, 3)
        out = np.empty((N, N, 4), dtype=np.float32)
        fn('glReadPixels', None, I, I, I, I, U, U, P)(0, 0, N, N, RGBA, FLOAT, out.ctypes.data)
        assert error() == 0
        assert np.all(out[:, :, 3] == 1)
        return out[:, :, :3]

    # The entire plant edge, including the penumbra, must be the same
    # filtered visibility multiplied by the in-front transmission.
    shades = [(1., .2, .5, .25), (.25, .6, .9, .375), (.75, .3, .7, .125)]
    t = np.cumprod([transmission(s, i == 1) for i, s in enumerate(shades)], axis=0)
    def plant():
        layer(.625, (1, 1, 1, .95), True, (0, 0, N//2, N))
    for reverse in [False, True]:
        start()
        if reverse:
            plant()
        for i in ([2, 1, 0] if reverse else [0, 1, 2]):
            layer((i+1)/8, shades[i], (i == 1))
        if not reverse:
            plant()
        layer(.75, shades[1])  # curtain behind the solid receiver
        layer(.03125, (0, 0, 0, .04))
        for z, expected in zip([.125, .25, .375, .625], [1., *t]):
            assert np.max(np.abs(view(z) - expected)) < 3e-6, ('receiver depth', z)
        reference = view(.875, 0)
        assert np.any((reference > 0) & (reference < 1))
        expected = reference * t[2] * transmission(shades[1])
        np.testing.assert_allclose(view(.875), expected, atol=3e-6)
        np.testing.assert_array_equal(view(.875, 2), reference)
        assert np.max(reference[:, :N//2-8]) == 0 and np.min(reference[:, N//2+8:]) == 1
    # Reuse the same directory without clearing the node pool. The previous
    # four full layers must no longer contribute. Exercise both colour spaces.
    rgb = (.03, .5, .82)
    fn('glClearTexImage', None, U, I, U, U, P)(white, 0, RGBA, FLOAT, (F * 4)(*rgb, 1))
    for frame in range(2, 12):
        barrier(0x2200)
        clear(heap, R32UI, 4, 4, RED_INT, UINT, C.byref(U(frame*SLOTS+1)))
        clear(heap, R32UI, (SLOTS+BUCKETS)*4, BUCKETS*4, RED_INT, UINT, C.byref(U(0)))
        pbr = bool(frame & 1)
        layer(.125, shades[1], pbr)
        assert np.max(np.abs(view(.25) - transmission(shades[1], pbr, rgb))) < 3e-6
    fn('glClearTexImage', None, U, I, U, U, P)(white, 0, RGBA, FLOAT, (F * 4)(1, 1, 1, 1))
    # Losing every node must leave the entire solid comparison intact.
    start(True)
    plant()
    for i, rgba in enumerate(shades):
        layer((i+1)/8, rgba, bool(i & 1))
    np.testing.assert_array_equal(view(.875), reference)
    np.testing.assert_array_equal(view(.5), 1)
    fn('glUniform3f', None, I, F, F, F)(plane, .05, -.05, 1./512.)
    np.testing.assert_array_equal(view(.875), reference)
    fn('glUniform3f', None, I, F, F, F)(plane, 0., 0., 0.)
    # Exhaust only one ray. Another ray must still transmit colour.
    start()
    plant()
    for i in range(129):
        layer(.125 + i/1024, shades[0], box=(4, 4, 1, 1))
    layer(.25, shades[1], True, (52, 4, 1, 1))
    before = view(.5)
    np.testing.assert_array_equal(before[4, 4], 1)
    np.testing.assert_allclose(before[4, 52], transmission(shades[1], True), atol=3e-6)
    np.testing.assert_array_equal(view(.875)[4, 4], 0)
    print('GL 4.6 transmission passed: 512 tile, both writers, depth order, 4 sheets, '
          'penumbra, full heap, 129 hits, neighbouring ray and solid-only fallback')


if __name__ == '__main__':
    run(check)
