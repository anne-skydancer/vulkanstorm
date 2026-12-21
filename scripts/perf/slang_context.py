# SPDX-License-Identifier: GPL-3.0-or-later
"""Use the same OpenGL 4.6 surface as the viewer comparisons on each platform."""
import ctypes as C
from pathlib import Path
import sys


if not __debug__:
    raise RuntimeError('Run without -O so context and comparison checks are enabled')


if sys.platform == 'win32':
    from gl_test_context import (I, P, S, U, context, fn, get_string, gl, hdc, program,
                                 user, use, window)

    def run_core(compare):
        attribs = (I * 7)(0x2091, 4, 0x2092, 6, 0x9126, 1, 0)
        core = fn('wglCreateContextAttribsARB', P, P, P, P)(hdc, None, attribs)
        assert core and gl.wglMakeCurrent(hdc, core)
        gl.wglDeleteContext(context)
        try:
            compare()
        finally:
            gl.wglMakeCurrent(None, None)
            gl.wglDeleteContext(core)
            user.ReleaseDC(window, hdc)
            user.DestroyWindow(window)
else:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tests'))
    from renderer_ui_gl import I, P, S, U, fn, program, run as run_sdl

    # Resolve GL addresses only after the hidden SDL window owns a context.
    def get_string(name):
        return fn('glGetString', C.c_char_p, U)(name)

    def use(shader):
        fn('glUseProgram', None, U)(shader)

    def run_core(compare):
        def in_context():
            print('GL:', get_string(0x1F02).decode(), get_string(0x1F01).decode(), flush=True)
            compare()
        run_sdl(in_context)
