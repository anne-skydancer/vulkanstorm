# SPDX-License-Identifier: GPL-3.0-or-later
"""Read the actual UVs from mixed standard and planar Area 5 draws, including casters."""

import struct
import numpy as np

import area5_gpu_parity_gl as gl
from area5_gpu_parity_gl import I, P, S, U, fn, p


def projected(position, normal, scale):
    # Firestorm 7.2.5 LLFace::planarProjection. Work in the volume's native basis.
    x, y, _ = normal
    if abs(x) >= 0.5:
        b = [0, -1 if x < 0 else 1, 0]
    else:
        b = [-1 if y > 0 else 1, 0, 0]
    b = np.asarray(b, dtype=np.float32)
    pos = position * scale
    return (0.5 + 2 * np.dot(b, pos), 0.5 - 2 * np.dot(np.cross(b, normal), pos))


def run():
    eye = np.eye(4, dtype=np.float32)
    view = gl.make_view_block_bytes(eye, eye)[0]
    bind = fn('glBindBufferBase', None, U, U, U)

    def buffer(raw):
        return p.create_buffer(np.frombuffer(raw, dtype=np.uint8))

    bind(0x8A11, 8, buffer(view))
    norm = np.array([[1, 0, 0], [-1, 0, 0], [0, 1, 0], [0, -1, 0],
                     [0, 0, 1], [0, 0, -1], [0.5, 0.5, 0.70710677],
                     [-0.5, -0.5, 0.70710677], [0.499, 0.5, 0.7078128]], np.float32)
    n = len(norm)
    v = np.random.default_rng(710).uniform(-0.5, 0.5, (n, 4)).astype(np.float32)
    sh = np.zeros((n, 12), np.float32)
    sh[:, :3] = norm
    sh[:, 4:8] = [1, 0, 0, 1]
    sh[:, 8:10] = v[:, :2] + 0.5
    scale = np.array([4.75, 0.125, 12.5], np.float32)
    native = np.array([projected(a[:3], b, scale) for a, b in zip(v, norm)], np.float32)
    uv = np.vstack((sh[:, 8:10], native))
    place = bytearray(gl.make_placement_bytes(3576.24)[1])
    struct.pack_into('<3f', place, 176, *scale)
    bind(p.SSBO, 0, buffer(bytes(208) + place))
    idx = p.create_buffer(np.arange(n, dtype=np.uint16))
    orders = buffer(bytes(32) + gl.make_order_bytes(1, 1, 0) + gl.make_order_bytes(1, 2, 0))
    pos, shading = p.create_buffer(v), p.create_buffer(sh)
    result = np.empty_like(uv)
    feedback = p.create_buffer(np.zeros_like(uv))
    bind(0x8C8E, 0, feedback)
    count = 0
    for pbr in (False, True):
        def look(planar):
            row = bytearray(gl.make_look_bytes())
            struct.pack_into('<I', row, 152, (16 if pbr else 0) | (2 if planar else 0))
            if pbr:
                struct.pack_into('<4f', row, 64, 1.0, 1.0, 0.0, 0.0)
                struct.pack_into('<4f', row, 96, 0.0, 0.0, 1.0, 1.0)
            else:
                struct.pack_into('<4f', row, 64, 0.8, 1.0, 1.0, 1.0)
                struct.pack_into('<f', row, 80, 0.6)
                struct.pack_into('<4f', row, 96, -1.25, 0.75, 0.25, -0.125)
            return row

        bind(p.SSBO, 1, buffer(bytes(176) + look(False) + look(True)))
        expected = uv if pbr else ((uv - 0.5) @ np.array([[0.8, -0.6], [0.6, 0.8]], np.float32)
                                   * [-1.25, 0.75] + [0.75, 0.375])
        mask = ('GLTF_MASK',) if pbr else ()
        stages = [('meshPbrV' if pbr else 'meshDiffuseV', ()),
                  ('meshSunShadowMaskV', mask), ('meshLocalShadowV', ('MASKED',) + mask)]
        for pull in (False, True):
            vao = gl.create_mesh_vao(pos, shading, 0, orders, idx, pull, False)
            fn('glBindVertexArray', None, U)(vao)
            bind(p.SSBO, 3, pos if pull else 0)
            bind(p.SSBO, 4, shading if pull else 0)
            for name, flags in stages:
                varying = 'base_color_texcoord' if name == 'meshPbrV' else 'vary_texcoord0'
                src = gl.mesh_stage_sources(name, flags + (('MESH_PULL',) if pull else ()))
                gl.use(gl.link_program(src, tf_varyings=[varying]))
                fn('glEnable', None, U)(0x8C89)
                fn('glBeginTransformFeedback', None, U)(4)
                fn('glDrawElementsInstancedBaseVertexBaseInstance', None, U, I, U, P, I, I, U)(
                    4, n, 0x1403, None, 2, 0, 1)
                fn('glEndTransformFeedback', None)()
                fn('glDisable', None, U)(0x8C89)
                fn('glGetNamedBufferSubData', None, U, S, S, P)(feedback, 0, result.nbytes, result.ctypes.data)
                gl.checked(name)
                np.testing.assert_allclose(result, expected, atol=2e-6, rtol=2e-7, err_msg=str((name, flags, pull)))
                count += len(result)
    print(f'Area 5 standard and planar surface, sun and local UVs checked {count}')


if __name__ == '__main__':
    p.run(run)
