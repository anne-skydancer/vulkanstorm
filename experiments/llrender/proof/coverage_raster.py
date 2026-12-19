# SPDX-License-Identifier: GPL-3.0-or-later
"""Layered fixed-location D32F MSAA and unresolved, sample-by-sample vertex readback."""
import ctypes as C
from functools import cache
from pathlib import Path
import tempfile

import split_filter as sf
import numpy as np
from replay import require
from room_gpu import (Renderer, FRAMEBUFFER, DEPTH, DEPTH_TEST, DISCARD, SSBO, FRAME,
                      VERTICES, INDICES, COMMANDS, SAMPLES, U, I, P, S, B, FLOAT, UINT)

SIDE = sf.SIDE
MS_ARRAY, D32F, MULTISAMPLE = 0x9102, 0x8CAC, 0x809D


@cache
def read_shader():
    with tempfile.TemporaryDirectory(dir=sf.tr.REPO/'.fixture-tmp/m01') as tmp:
        return sf.tr.build(Path(tmp), 'coverage_raster.slang', 'readSamples', [5,6],
                           'vert', first_zero=True)


class Raster:
    """Borrow Renderer vertex, index and indirect buffers. Own all multisample storage."""
    def __init__(self, g, src, faces, samples):
        require(samples in (4,8) and faces.shape[1:] == (4,4) and len(faces), 'invalid MSAA setup')
        require(g.width == g.height == SIDE, 'unexpected viewport size')
        g._active()
        self.g, self.n, self.samples = g, len(faces), samples
        self.tex, self.fb = U(), U()
        self.vaos, self.buffers = (U*2)(), (U*3)()
        self.cast = self.extract = self.draws = 0
        try:
            self._open(src, faces)
        except BaseException:
            self.close()
            raise

    def _open(self, src, faces):
        g = self.g
        fn = g.ctx['fn']
        self.bind = fn('glBindFramebuffer',None,U,U)
        self.select = fn('glBindVertexArray',None,U)
        self.texture = fn('glBindTextureUnit',None,U,U)
        self.base = fn('glBindBufferBase',None,U,U,U)
        self.points = fn('glDrawArraysInstancedBaseInstance',None,U,I,I,I,U)
        self.zero = C.c_float(0)
        self.cast = g.ctx['program']([(0x8B31,src['cast']),(0x8B30,src['solid'])])
        self.extract = g.ctx['program']([(0x8B31,read_shader())])

        fn('glCreateTextures',None,U,I,P)(MS_ARRAY,1,C.byref(self.tex))
        fn('glTextureStorage3DMultisample',None,U,I,U,I,I,I,B)(
            self.tex,self.samples,D32F,SIDE,SIDE,self.n,1)
        g._check(f'allocating {self.samples}x D32F MSAA')
        fn('glCreateFramebuffers',None,I,P)(1,C.byref(self.fb))
        fn('glNamedFramebufferTexture',None,U,U,U,I)(self.fb,DEPTH,self.tex,0)
        fn('glNamedFramebufferDrawBuffer',None,U,U)(self.fb,0)
        fn('glNamedFramebufferReadBuffer',None,U,U)(self.fb,0)
        require(fn('glCheckNamedFramebufferStatus',U,U,U)(self.fb,FRAMEBUFFER)==0x8CD5,
                'incomplete MSAA framebuffer')
        self.bind(FRAMEBUFFER,self.fb)
        actual = I()
        fn('glGetIntegerv',None,U,P)(0x80A9,C.byref(actual))  # GL_SAMPLES
        require(actual.value == self.samples, f'requested {self.samples} samples, got {actual.value}')
        self.locations = np.empty((self.samples,2),'f4')
        position = fn('glGetMultisamplefv',None,U,U,P)
        for i, xy in enumerate(self.locations):
            position(0x8E50,i,xy.ctypes.data)  # GL_SAMPLE_POSITION, lower-left origin
        require(np.all((self.locations>=0)&(self.locations<1)) and
                len(np.unique(self.locations,axis=0))==self.samples, 'invalid MSAA pattern')
        self.locations -= .5

        # Isolate descriptor storage and VAOs so other replays cannot change
        # our face matrices or layer IDs between draws. No full-size resolve.
        fn('glCreateBuffers',None,I,P)(3,self.buffers)
        storage = fn('glNamedBufferStorage',None,U,S,P,U)
        views = np.ascontiguousarray(faces,'f4')
        layers = np.arange(self.n,dtype='u4')
        storage(self.buffers[0],views.nbytes,views.ctypes.data,0)
        storage(self.buffers[1],layers.nbytes,layers.ctypes.data,0)
        storage(self.buffers[2],SIDE*SIDE*self.samples*4,None,0)
        fn('glCreateVertexArrays',None,I,P)(2,self.vaos)
        vertex = fn('glVertexArrayVertexBuffer',None,U,U,U,S,I)
        bind = fn('glVertexArrayAttribBinding',None,U,U,U)
        for vao, loc in zip(self.vaos,(1,0)):
            vertex(vao,1,self.buffers[1],0,4)
            fn('glVertexArrayBindingDivisor',None,U,U,U)(vao,1,1)
            bind(vao,loc,1)
            fn('glVertexArrayAttribIFormat',None,U,U,I,U,U)(vao,loc,1,UINT,0)
            g.enable_attribute(vao,loc)
        cast = self.vaos[0]
        vertex(cast,0,g.buffers[VERTICES],0,12)
        bind(cast,0,0)
        fn('glVertexArrayAttribFormat',None,U,U,I,U,B,U)(cast,0,3,FLOAT,0,0)
        g.enable_attribute(cast,0)
        fn('glVertexArrayElementBuffer',None,U,U)(cast,g.buffers[INDICES])
        g._check('multisample setup')

    def draw(self, work):
        """Clear all layers to zero and draw (indirect byte offset, command count)."""
        g = self.g
        g._active()
        self.bind(FRAMEBUFFER,self.fb)
        self.select(self.vaos[0])
        self.base(SSBO,FRAME,self.buffers[0])
        g.use(self.cast)
        g.disable(0x0B44)  # Both windings.
        g.enable(DEPTH_TEST)
        g.write(1)
        # The fragment stage writes no depth. Fixed-function coverage and
        # depth testing run at sample positions without per-sample shading.
        g.enable(MULTISAMPLE)
        g.clear(0x1801,0,C.byref(self.zero))
        g.elements(4,UINT,*work,0)
        self.base(SSBO,FRAME,g.buffers[FRAME])
        self.select(g.vao)
        g._check('MSAA caster draw')
        self.draws += 1

    def read(self, layer):
        """Return float32 [y,x,sample] with lower-left origin and no averaging."""
        g = self.g
        g._active()
        require(0 <= layer < self.n, 'invalid MSAA layer')
        out = np.empty((SIDE,SIDE,self.samples),'f4')
        self.bind(FRAMEBUFFER,0)
        self.select(self.vaos[1])
        self.base(SSBO,SAMPLES,self.buffers[2])
        self.texture(6,self.tex)
        g.use(self.extract)
        g.enable(DISCARD)
        self.points(0,0,SIDE*SIDE,1,layer)
        g.disable(DISCARD)
        g.barrier(0x0200 | 0x2000)  # Buffer readback and subsequent SSBO writes.
        g.read(self.buffers[2],0,out.nbytes,out.ctypes.data)
        self.texture(6,0)
        self.select(g.vao)
        self.base(SSBO,SAMPLES,g.buffers[SAMPLES])
        self.bind(FRAMEBUFFER,self.fb)
        g.use(self.cast)
        g._check('MSAA sample readback')
        require(np.all((out>=0)&(out<=1)), 'invalid sample depth')
        return out

    def close(self):
        if self.g is None:
            return
        g = self.g
        g._active()
        fn = g.ctx['fn']
        g.use(0)
        fn('glDeleteFramebuffers',None,I,P)(1,C.byref(self.fb))
        fn('glDeleteTextures',None,I,P)(1,C.byref(self.tex))
        fn('glDeleteVertexArrays',None,I,P)(2,self.vaos)
        fn('glDeleteBuffers',None,I,P)(3,self.buffers)
        for program in (self.cast,self.extract):
            if program:
                fn('glDeleteProgram',None,U)(program)
        self.g = None
        g._check('MSAA release')


def controls(g, src, samples):
    # Project a planar depth gradient and a partial vertical edge into
    # separate layers. Compare every physical sample with its own location.
    face = np.eye(4,dtype='f4')[[3,0,1,2]]
    face[0,3],face[3,3] = 1,9
    gl = Raster(g,src,np.stack((face,face)),samples)
    try:
        cut = SIDE/2+17/32
        corners = [(-1,-1),(1,-1),(1,1),(-1,1)]
        verts = []
        for x,y in corners:
            depth = .5+x/8+y/16
            t = 9/(1+8*depth)
            verts.append((x*t,y*t,t))
        verts.extend((2*(-1 if x<0 else 2*cut/SIDE-1),2*y,2) for x,y in corners)
        g._put(VERTICES,np.array(verts,'f4'))
        g._put(INDICES,np.array([0,1,2,0,2,3],'u4'))
        g._put(COMMANDS,np.array([[6,1,0,0,0],[6,1,0,4,1]],'u4'))
        gl.draw((0,2))
        x = np.arange(SIDE)[None,:,None]+.5+gl.locations[:,0]
        y = np.arange(SIDE)[:,None,None]+.5+gl.locations[:,1]
        expected = .5+(2*x/SIDE-1)/8+(2*y/SIDE-1)/16
        error = float(abs(gl.read(0)-expected).max())
        require(error<5e-7, f'per-sample depth error {error}')
        edge = gl.read(1)
        require(np.all(edge==np.where(x<cut,7/16,0)) and
                0 < np.count_nonzero(edge[0,SIDE//2]) < samples, 'wrong partial coverage')
        gl.draw((20,1))
        require(not gl.read(0).any() and np.array_equal(gl.read(1),edge), 'stale layer')
        return dict(samples=samples, locations=gl.locations.tolist(), max_error=error,
                    partial_pixel_coverage=int(np.count_nonzero(edge[0,SIDE//2])))
    finally:
        gl.close()


if __name__ == '__main__':
    shaders = sf.shaders()
    with Renderer(SIDE,SIDE) as gpu:
        for count in (4,8):
            print(controls(gpu,shaders,count))
