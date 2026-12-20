# SPDX-License-Identifier: GPL-3.0-or-later
"""One hidden WGL core context. MDI vertex fetch and interleaved feedback only."""
import ctypes as C
from pathlib import Path
import re
import runpy
import sys
from unittest.mock import patch

import numpy as np

import skin

I, U, P, S = C.c_int, C.c_uint, C.c_void_p, C.c_ssize_t
FIELDS = ('clip', 'world', 'normal', 'tangent', 'weights', 'uv01', 'uv2', 'tint',
          'glow', 'shadow', 'eye', 'viewNormal', 'viewTangent', 'combined')
# Seven vec4s plus two packed normalized byte attributes. The new path
# instead uses that last slot for the original tangent and fetches both
# byte attributes from the placement record with instance divisor 1.
STRIDE = 128
ROWS = 48


def require(condition, detail):
    if not condition:
        raise AssertionError(detail)


class Driver:
    def __init__(self):
        script = Path(__file__).resolve().parents[4]/'scripts/perf/gl_test_context.py'
        with patch.object(sys, 'argv', [str(script)]):
            ctx = runpy.run_path(str(script))
        self.ctx = ctx
        fn, gl, dc = ctx['fn'], ctx['gl'], ctx['hdc']
        self.fn = fn
        create = fn('wglCreateContextAttribsARB', P, P, P, C.POINTER(I))
        self.core = create(dc, None, (I*9)(0x2091,4,0x2092,6,0x9126,1,0x2094,1,0))
        require(self.core and gl.wglMakeCurrent(dc, self.core), 'GL 4.6 core unavailable')
        gl.wglDeleteContext(ctx['context'])
        def integer(key):
            value = I()
            fn('glGetIntegerv', None, U, P)(key, C.byref(value))
            return value.value
        require((integer(0x821B), integer(0x821C)) >= (4,6) and integer(0x9126) & 1 and
                integer(0x821E) & 2 and integer(0x8C8A) >= 4 * len(FIELDS), 'core/debug/feedback limits')
        self.device = [ctx['get_string'](id).decode() for id in (0x1F01,0x1F02)]
        self.programs = {}
        self.check('core context')

    def check(self, where):
        error = self.fn('glGetError', U)()
        require(error == 0, f'{where}: GL error 0x{error:x}')

    def close(self):
        gl, user = self.ctx['gl'], self.ctx['user']
        self.ctx['use'](0)
        for prog in self.programs.values():
            self.fn('glDeleteProgram', None, U)(prog)
        gl.wglMakeCurrent(None, None)
        gl.wglDeleteContext(self.core)
        user.ReleaseDC(self.ctx['window'], self.ctx['hdc'])
        user.DestroyWindow(self.ctx['window'])

    def program(self, code):
        if code in self.programs:
            return self.programs[code]
        outputs = re.findall(r'layout\(location\s*=\s*(\d+)\)\s*out vec4 (\w+);', code)
        names = [name for i, name in sorted((int(i), n) for i,n in outputs)]
        require(len(names) == len(FIELDS)-1 and all(field in name for field,name in
                zip(FIELDS[1:], names)), f'feedback interface changed {names}')
        prog = self.ctx['program']([(0x8B31,code)])
        varyings = (C.c_char_p * len(FIELDS))(b'gl_Position', *(n.encode() for n in names))
        self.fn('glTransformFeedbackVaryings', None, U,I,P,U)(prog,len(FIELDS),varyings,0x8C8C)
        self.ctx['link'](prog)
        status, log = I(), C.create_string_buffer(8192)
        self.ctx['program_iv'](prog,0x8B82,C.byref(status))
        self.ctx['program_log'](prog,len(log),None,log)
        require(status.value, log.value.decode())
        self.programs[code] = prog
        return prog

    def draw(self, code, vertices, indices, commands, rows, *, candidate):
        fn = self.fn
        self.ctx['use'](self.program(code))
        require(vertices.shape[1:] == (STRIDE//4,) and vertices.dtype == np.float32
                and indices.dtype == np.uint16 and commands.dtype == np.uint32
                and commands.shape == (len(rows)-1,5) and commands[:,0].sum() == len(indices)
                and rows.shape[1:] == (ROWS,4) and rows.dtype == np.float32, 'input layout')
        target = np.full((len(indices),len(FIELDS),4), np.nan, np.float32)
        buffers = []
        def upload(array):
            require(array.flags.c_contiguous, 'non-contiguous upload')
            obj = U()
            fn('glCreateBuffers',None,I,P)(1,C.byref(obj))
            fn('glNamedBufferStorage',None,U,S,P,U)(obj,array.nbytes,array.ctypes.data,0)
            buffers.append(obj.value)
            return obj.value

        vao = U()
        fn('glCreateVertexArrays',None,I,P)(1,C.byref(vao))
        fn('glBindVertexArray',None,U)(vao)
        try:
            stream, state = upload(vertices), upload(rows)
            fn('glVertexArrayVertexBuffer',None,U,U,U,S,I)(vao,0,stream,0,STRIDE)
            if candidate:
                fn('glVertexArrayVertexBuffer',None,U,U,U,S,I)(vao,1,state,44*16,ROWS*16)
                fn('glVertexArrayBindingDivisor',None,U,U,U)(vao,1,1)
            for i in range(10 if candidate else 9):
                packed = i in (7,8)
                binding = int(candidate and packed)
                offset = (i-7)*4 + (0 if candidate else 112) if packed else i*16
                if i == 9:
                    offset = 112
                fn('glEnableVertexArrayAttrib',None,U,U)(vao,i)
                fn('glVertexArrayAttribBinding',None,U,U,U)(vao,i,binding)
                fn('glVertexArrayAttribFormat',None,U,U,I,U,C.c_ubyte,U)(
                    vao,i,4,0x1401 if packed else 0x1406,packed,offset)
            fn('glVertexArrayElementBuffer',None,U,U)(vao,upload(indices))
            fn('glBindBuffer',None,U,U)(0x8F3F,upload(commands))
            bind = fn('glBindBufferBase',None,U,U,U)
            bind(0x90D2,0,state)
            bind(0x90D2,skin.BINDING,upload(skin.palette()))
            feedback = upload(target)
            bind(0x8C8E,0,feedback)
            self.check('buffer setup')
            fn('glEnable',None,U)(0x8C89)  # RASTERIZER_DISCARD
            fn('glBeginTransformFeedback',None,U)(0)  # GL_POINTS, one result per index
            fn('glMultiDrawElementsIndirect',None,U,U,P,I,I)(0,0x1403,None,len(commands),20)
            fn('glEndTransformFeedback',None)()
            fn('glDisable',None,U)(0x8C89)
            fn('glGetNamedBufferSubData',None,U,S,S,P)(feedback,0,target.nbytes,target.ctypes.data)
            self.check('indexed feedback')
            require(np.isfinite(target).all(), 'non-finite lane or incomplete feedback')
            return target
        finally:
            fn('glDeleteVertexArrays',None,I,P)(1,C.byref(vao))
            fn('glDeleteBuffers',None,I,P)(len(buffers),(U*len(buffers))(*buffers))
