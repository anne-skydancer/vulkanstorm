# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the viewer's static PBR positions against Slang indirect draws on WGL.

Run from the repo root on Windows with a GL 4.6 driver and shader tools on PATH.
    python -B scripts/perf/slang_world.py
To use already validated output and skip compilation, run
    python -B scripts/shaders/build.py --check --emit-dir .fixture-tmp/stages
    python -B scripts/perf/slang_world.py --stages .fixture-tmp/stages

A synthetic tiled floor and large sheet exercise static positions, indirect
indexing, exact clip coordinates and D24/D32F depth on this driver. The integer
output identifies which draw won each pixel after the sheet's depth test.
This does not exercise skinning, shading, blending, viewer scheduling or a Vulkan
runtime. Pixel counts include repeated camera views and index formats. No frame
performance conclusions can be drawn from synchronous validation readbacks.
"""
import argparse
import ctypes as C
import math
from pathlib import Path
import struct
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
VIEW = ROOT / 'indra/newview'
DEFERRED = VIEW / 'app_settings/shaders/class1/deferred'
WIDTH, HEIGHT = 320, 192
CAMERAS = ((7, 19), (23, -11), (45, 39), (55, 78), (58, 1), (68, 47), (82, 20))
VERT, FRAG = 0x8B31, 0x8B30
FLOAT, UNSIGNED_INT, UNSIGNED_SHORT = 0x1406, 0x1405, 0x1403
FRAMEBUFFER, COLOR, DEPTH = 0x8D40, 0x1800, 0x1801
D24, D32F = 0x81A6, 0x8CAC
COMMAND = struct.Struct('<IIIiI')  # llgeometry::gl46::Command
F = C.c_float
ORIGINAL_FRAGMENT = """#version 460 core
uniform uint tag;
layout(location = 0) out uint winner;
void main() { winner = tag; }
"""
# Negative control only. Precomposing P and MV in float can flip the depth
# test of a wide sheet against a tiled floor at high Z.
PRECOMPOSED = """#version 460 core
invariant gl_Position;
layout(location = 0) in vec3 position;
uniform mat4 mvp;
void main() { gl_Position = mvp * vec4(position, 1.0); }
"""


def require(condition, detail):
    if not condition:
        raise AssertionError(detail)


def compile_stages(dest):
    sys.path.insert(0, str(ROOT / 'scripts'))
    from shaders import build
    build.compiler_version()
    build.family(dest, 'world')


def programs(dest):
    vertex = (dest / 'worldVertex.vert').read_text(encoding='utf-8')
    fragment = (dest / 'worldCoverage.frag').read_text(encoding='utf-8')
    require('invariant gl_Position;' in vertex and 'gl_BaseInstance' in vertex,
            'indirect position contract missing')
    prefix = '#version 460 core\n'
    original = program([
        (VERT, prefix + (DEFERRED / 'pbropaqueV.glsl').read_text(encoding='utf-8')),
        (VERT, prefix + (DEFERRED / 'textureUtilV.glsl').read_text(encoding='utf-8')),
        (FRAG, ORIGINAL_FRAGMENT)])
    control = program([(VERT, PRECOMPOSED), (FRAG, ORIGINAL_FRAGMENT)])
    candidate = program([(VERT, vertex), (FRAG, fragment)])
    # Match the viewer's reserved position location, even when the driver
    # initially chose a different order for the reference's loose attributes.
    fn('glBindAttribLocation', None, U, U, C.c_char_p)(original, 0, b'position')
    fn('glLinkProgram', None, U)(original)
    for shader in (original, control):
        require(fn('glGetAttribLocation', I, U, C.c_char_p)(shader, b'position') == 0,
                'position attribute location')
    return original, control, candidate


def buffer(data):
    name = U()
    fn('glCreateBuffers', None, I, P)(1, C.byref(name))
    fn('glNamedBufferStorage', None, U, S, P, U)(name, len(data), data, 0)
    return name.value


def target(depth_format):
    fbo, textures = U(), (U * 2)()
    fn('glCreateFramebuffers', None, I, P)(1, C.byref(fbo))
    fn('glCreateTextures', None, U, I, P)(0x0DE1, 2, textures)
    for tex, attachment, fmt in zip(textures, (0x8CE0, 0x8D00), (0x8236, depth_format)):
        fn('glTextureStorage2D', None, U, I, U, I, I)(tex, 1, fmt, WIDTH, HEIGHT)
        fn('glNamedFramebufferTexture', None, U, U, U, I)(fbo, attachment, tex, 0)
    fn('glBindFramebuffer', None, U, U)(FRAMEBUFFER, fbo)
    require(fn('glCheckFramebufferStatus', U, U)(FRAMEBUFFER) == 0x8CD5, 'incomplete framebuffer')
    return fbo, textures


def readback():
    read = fn('glReadPixels', None, I, I, I, I, U, U, P)
    rgba = (U * (WIDTH * HEIGHT))()
    z = (F * (WIDTH * HEIGHT))()
    read(0, 0, WIDTH, HEIGHT, 0x8D94, UNSIGNED_INT, rgba)  # GL_RED_INTEGER
    read(0, 0, WIDTH, HEIGHT, 0x1902, FLOAT, z)
    require(fn('glGetError', U)() == 0, 'GL error')
    return bytes(rgba), bytes(z)


def camera(z, tilt, azimuth):
    # Return column-major matrices. World vertices already include altitude.
    half = math.tan(math.radians(30))
    n, f = .1, 128.0
    projection = (F * 16)(HEIGHT / WIDTH / half, 0, 0, 0,
                          0, 1 / half, 0, 0,
                          0, 0, -(f + n) / (f - n), -1,
                          0, 0, -2 * n * f / (f - n), 0)
    az, pitch = map(math.radians, (azimuth, tilt))
    s, c = math.sin(az), math.cos(az)
    u, v = math.sin(pitch), math.cos(pitch)

    def model_view(x, y):
        dx, dy = x - 1.75, y + 2.25
        forward = s * dx + c * dy
        return (F * 16)(c, u*s, -v*s, 0,
                        -s, u*c, -v*c, 0,
                        0, v, u, 0,
                        c*dx - s*dy, u*forward - v*z, -v*forward - u*z - 15, 1)
    return projection, model_view


def precompose(projection, model_view):
    def element(row, col):
        value = 0.
        for k in range(4):
            value = F(value + F(projection[row + 4*k] * model_view[4*col + k]).value).value
        return value
    return (F * 16)(*(element(r, c) for c in range(4) for r in range(4)))


def scene(z, tilt, azimuth, index_type):
    projection, model_view = camera(z, tilt, azimuth)
    dx, dy = 30.5 / 8, 49.0 / 8
    # Deliberately skip one vertex, one index, one command and the first
    # three draw records. Splitting a submission must never renumber a row.
    vertices = [(0., 0., 0.)]
    indices = [0]
    packed = bytes(COMMAND.size)
    records = bytearray(80 * 70)
    direct = []
    for i in range(66):
        if i < 64:
            x, y = dx * (i % 8 - 3.5), dy * (i // 8 - 3.5)
            w, h, height = dx, dy, z
            tag = 1 + i
        else:
            x = y = 0.
            w, h, height = 30.5, 49.0, z + 1 / 1024
            tag = 65
        view = model_view(x, y)
        row = 3 + (i * 59) % 67
        struct.pack_into('<16f4I', records, 80 * row, *view, tag, 0, 0, 0)
        first, base = len(indices), len(vertices)
        vertices.extend([(w * a, h * b, height) for a, b in
                         ((-.5, -.5), (.5, -.5), (.5, .5), (-.5, .5))])
        triangles = [0, 1, 2, 0, 2, 3]
        # The sheet is two commands so both depths are drawn via MDI.
        if i >= 64:
            triangles = triangles[:3] if i == 64 else triangles[3:]
        indices.extend(triangles)
        count = len(indices) - first
        packed += COMMAND.pack(count, 1, first, base, row)
        direct.append((count, first, base, view, tag))
    index_fmt = 'H' if index_type == UNSIGNED_SHORT else 'I'
    vao = U()
    fn('glCreateVertexArrays', None, I, P)(1, C.byref(vao))
    vbo = buffer(b''.join(struct.pack('<3f', *v) for v in vertices))
    ebo = buffer(struct.pack(f'<{len(indices)}{index_fmt}', *indices))
    frame, draws, commands = buffer(bytes(projection)), buffer(bytes(records)), buffer(packed)
    fn('glVertexArrayVertexBuffer', None, U, U, U, S, I)(vao, 0, vbo, 0, 12)
    fn('glVertexArrayElementBuffer', None, U, U)(vao, ebo)
    fn('glVertexArrayAttribFormat', None, U, U, I, U, C.c_ubyte, U)(vao, 0, 3, FLOAT, 0, 0)
    fn('glEnableVertexArrayAttrib', None, U, U)(vao, 0)
    fn('glBindVertexArray', None, U)(vao)
    bind = fn('glBindBufferBase', None, U, U, U)
    bind(0x8A11, 4, frame)
    bind(0x90D2, 5, draws)
    fn('glBindBuffer', None, U, U)(0x8F3F, commands)
    return vao, (U * 5)(vbo, ebo, frame, draws, commands), projection, direct


def draw(shader, mode, index_type, projection, direct, feedback=False):
    use(shader)
    fn('glClearBufferuiv', None, U, I, P)(COLOR, 0, (U * 4)())
    fn('glClearBufferfv', None, U, I, P)(DEPTH, 0, (F * 1)(1))
    multi = fn('glMultiDrawElementsIndirect', None, U, U, P, I, I)
    single = fn('glDrawElementsBaseVertex', None, U, I, U, P, I)
    matrix = fn('glUniformMatrix4fv', None, I, I, C.c_ubyte, P)
    number = fn('glUniform1ui', None, I, U)

    def location(name):
        loc = fn('glGetUniformLocation', I, U, C.c_char_p)(shader, name)
        require(loc >= 0, name)
        return loc

    if mode in ('reference', 'precomposed'):
        idx = location(b'tag')
        if mode == 'reference':
            matrix(location(b'projection_matrix'), 1, 0, projection)
        mat = location(b'modelview_matrix' if mode == 'reference' else b'mvp')
    if feedback:
        fn('glBeginTransformFeedback', None, U)(4)
    result = []
    for begin, end in ((0, 64), (64, 66)):
        if mode in ('reference', 'precomposed'):
            for count, first, base, view, tag in direct[begin:end]:
                matrix(mat, 1, 0, view if mode == 'reference' else precompose(projection, view))
                number(idx, tag)
                single(4, count, index_type, first * (2 if index_type == UNSIGNED_SHORT else 4), base)
        else:
            limit = 64 if mode == 'batch' else 13
            for i in range(begin, end, limit):
                multi(4, index_type, (1+i)*COMMAND.size, min(end - i, limit), COMMAND.size)
        if not feedback:
            result.append(readback())
    if feedback:
        fn('glEndTransformFeedback', None)()
    return result


def clip_feedback(oracle, candidate):
    # Link after the readbacks so requesting feedback cannot change the
    # compiler's choices in the main comparison. Rasterization can mask
    # a clip-space difference when the depth buffer rounds two values alike.
    for shader in (oracle, candidate):
        output = C.c_char_p(b'gl_Position')
        fn('glTransformFeedbackVaryings', None, U, I, P, U)(shader, 1, C.byref(output), 0x8C8C)
        fn('glLinkProgram', None, U)(shader)
        status = I()
        fn('glGetProgramiv', None, U, U, P)(shader, 0x8B82, C.byref(status))
        require(status.value, 'position feedback link')

    fn('glEnable', None, U)(0x8C89)  # RASTERIZER_DISCARD
    checked = 0
    for z in (0., 3576.234375):
        for tilt, az in CAMERAS:
            vao, buffers, projection, direct = scene(z, tilt, az, UNSIGNED_INT)
            count = sum(command[0] for command in direct)
            captures = []
            for shader, mode in ((oracle, 'reference'), (candidate, 'split')):
                size = count * 16
                # Start with NaN sentinels. An unwritten tail must not compare equal.
                name = U(buffer(b'\xff' * size))
                fn('glBindBufferBase', None, U, U, U)(0x8C8E, 0, name)
                draw(shader, mode, UNSIGNED_INT, projection, direct, feedback=True)
                positions = (F * (count * 4))()
                fn('glGetNamedBufferSubData', None, U, S, S, P)(name, 0, size, positions)
                require(not fn('glGetError', U)(), 'transform feedback error')
                require(all(map(math.isfinite, positions)), 'missing or nonfinite clip position')
                captures.append(bytes(positions))
                fn('glDeleteBuffers', None, I, P)(1, C.byref(name))
            require(captures[0] == captures[1], ('clip positions differ', z, tilt, az))
            checked += count
            fn('glDeleteBuffers', None, I, P)(5, buffers)
            fn('glDeleteVertexArrays', None, I, P)(1, C.byref(vao))
    fn('glDisable', None, U)(0x8C89)
    print(f'PASS {checked:,} byte-identical clip positions')


def compare(dest):
    print('Core', get_string(0x1F02).decode())
    mask = I()
    fn('glGetIntegerv', None, U, P)(0x9126, C.byref(mask))
    require(mask.value & 1, 'core context')
    oracle, control, candidate = programs(dest)
    fn('glEnable', None, U)(0x0B71)
    fn('glDepthFunc', None, U)(0x0203)  # LEQUAL
    fn('glViewport', None, I, I, I, I)(0, 0, WIDTH, HEIGHT)
    comparisons = pixels = rejected = changed = controls = 0
    for fmt in (D24, D32F):
        fbo, tex = target(fmt)
        for z in (0., 3576.234375):
            for tilt, az in CAMERAS:
                for typ in (UNSIGNED_SHORT, UNSIGNED_INT):
                    vao, buffers, projection, direct = scene(z, tilt, az, typ)
                    reference = draw(oracle, 'reference', typ, projection, direct)
                    tags = set(memoryview(reference[0][0]).cast('I'))
                    require(len(tags - {0}) >= 4, 'too few visible tiles')
                    require(65 in memoryview(reference[1][0]).cast('I'), 'no sheet')
                    for mode in ('batch', 'split'):
                        actual = draw(candidate, mode, typ, projection, direct)
                        for layer, ((c0, z0), (c1, z1)) in enumerate(zip(reference, actual)):
                            for name, a, b in (('coverage', c0, c1), ('depth', z0, z1)):
                                if a != b:
                                    delta = sum(x != y for x, y in zip(memoryview(a).cast('I'), memoryview(b).cast('I')))
                                    raise AssertionError((fmt, z, tilt, az, typ, mode, layer, name, delta))
                            comparisons += 1
                            pixels += WIDTH * HEIGHT
                    if z > 0 and typ == UNSIGNED_INT:
                        controls += 1
                        bad = draw(control, 'precomposed', typ, projection, direct)
                        changed += sum(x != y for x, y in zip(memoryview(reference[1][0]).cast('I'),
                                                            memoryview(bad[1][0]).cast('I')))
                        rejected += bad != reference
                    fn('glDeleteBuffers', None, I, P)(5, buffers)
                    fn('glDeleteVertexArrays', None, I, P)(1, C.byref(vao))
        fn('glDeleteFramebuffers', None, I, P)(1, C.byref(fbo))
        fn('glDeleteTextures', None, I, P)(2, tex)
    clip_feedback(oracle, candidate)
    use(0)
    for shader in (oracle, control, candidate):
        fn('glDeleteProgram', None, U)(shader)
    require(rejected and changed, 'precomposed control did not distinguish the regression')
    print(f'PASS {comparisons} exact R32UI winner and depth comparisons, {pixels:,} pixels')
    print(f'Precomposed control differed in {rejected}/{controls} high-altitude cases, {changed:,} winner changes')


def main():
    attribs = (I * 7)(0x2091, 4, 0x2092, 6, 0x9126, 1, 0)
    core = fn('wglCreateContextAttribsARB', P, P, P, P)(hdc, None, attribs)
    require(core and gl.wglMakeCurrent(hdc, core), 'OpenGL 4.6 core')
    gl.wglDeleteContext(context)
    try:
        if args.stages:
            compare(args.stages)
        else:
            scratch = ROOT / '.fixture-tmp'
            scratch.mkdir(exist_ok=True)
            with tempfile.TemporaryDirectory(dir=scratch) as name:
                compile_stages(Path(name))
                compare(Path(name))
    finally:
        gl.wglMakeCurrent(None, None)
        gl.wglDeleteContext(core)
        user.ReleaseDC(window, hdc)
        user.DestroyWindow(window)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stages', type=Path, help='Directory with worldVertex.vert and worldCoverage.frag')
    args, extra = parser.parse_known_args()
    sys.argv[1:] = extra  # gl_test_context handles --opengl
    from gl_test_context import I, P, S, U, context, fn, get_string, gl, hdc, program, user, use, window
    main()
