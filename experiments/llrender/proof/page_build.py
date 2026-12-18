# SPDX-License-Identifier: GPL-3.0-or-later
"""Build virtual point-shadow pages from triangles and consume them without a host read."""
import ctypes as C

import numpy as np

from transmission_test import Device, REPO, build
from vectors import LAYERS, REV, SIDE, check

EXT = 'GL_ARB_shader_viewport_layer_array'
U,I,B,P,F = C.c_uint,C.c_int,C.c_ubyte,C.c_void_p,C.c_float
SSBO, IMAGE, FETCH = 0x2000,0x20,0x8
ARRAY,FRAMEBUFFER,DEPTH = 0x8892,0x8D40,0x8D00
ALL = tuple(range(30))
# Independently permute depth layers and pairs of RGBA16 layers.
FIRST = tuple(2*((7*k+3)%30) for k in ALL)


def compile_stages(tmp):
    shaders = {}
    def stage(file,entry,kind,bindings=(),extensions=()):
        shaders[entry] = build(tmp,file+'.slang',entry,list(bindings),kind,extensions)
    stage('page_draw','pageVertex','vert')
    stage('page_draw','solid','frag')
    for entry in ['layeredVertex','clearLayer']:
        stage('page_array',entry,'vert',extensions=(EXT,))
    stage('page_builder','resetLayers','comp',[0,1,2,3])
    stage('page_builder','collect','frag',[0,1])
    stage('page_builder','publish','comp',[0,2,3])
    stage('page_builder','publishOpaque','comp',[2,3])
    stage('page_resolve','visibility','comp',[0,2,3,4,5,6,7])
    check('layout(early_fragment_tests)' in shaders['collect'],'late depth test')
    return shaders


class Writer:
    """One sequential queue. Only update slots after their previous reader."""
    def __init__(self, src):
        d = self.dev = Device(src['visibility'])
        fn = d.ctx['fn']
        n = I()
        fn('glGetIntegerv',None,U,P)(0x821D,C.byref(n))
        ext = fn('glGetStringi',C.c_char_p,U,U)
        self.layered = any(ext(0x1F03,i).decode()==EXT for i in range(n.value))
        self.version = d.ctx['get_string'](0x1F02).decode()
        self.gpu = d.ctx['get_string'](0x1F01).decode()
        fn('glGetIntegerv',None,U,P)(0x0D50,C.byref(n))
        self.subpixel_bits = n.value

        def program(*stages):
            return d.ctx['program']([(s,src[k]) for s,k in stages])
        vert,frag,comp = 0x8B31,0x8B30,0x91B9
        self.reset = program((comp,'resetLayers'))
        self.publish = program((comp,'publish'))
        self.opaque_only = program((comp,'publishOpaque'))
        self.solid = program((vert,'pageVertex'),(frag,'solid'))
        self.tint = program((vert,'pageVertex'),(frag,'collect'))
        if self.layered:
            self.clear_all = program((vert,'clearLayer'),(frag,'solid'))
            self.solid_all = program((vert,'layeredVertex'),(frag,'solid'))
            self.tint_all = program((vert,'layeredVertex'),(frag,'collect'))

        d.upload_pages(np.zeros((30,4),np.uint32),np.zeros((30,SIDE,SIDE),np.float32),
                       np.full((60,SIDE,SIDE,4),65535,np.uint16))
        buf = (U*4)()
        fn('glCreateBuffers',None,I,P)(4,buf)
        counts,self.jobs,self.required,self.mesh = buf
        self.counts = counts
        d.allocate(counts,30*SIDE*SIDE*4,None,0x88E8)
        for binding,name in [(0,counts),(3,self.jobs),(7,self.required)]:
            fn('glBindBufferBase',None,U,U,U)(0x90D2,binding,name)
        fn('glBindImageTexture',None,U,U,I,B,I,U,U)(1,d.maps[1],0,1,0,0x88B9,0x805B)

        # The core route binds one depth layer. The optional route indexes
        # the same attachment from the vertex stage for all active instances.
        self.fbos = (U*31)()
        fn('glCreateFramebuffers',None,I,P)(31,self.fbos)
        for i,fb in enumerate(self.fbos):
            if i==30:
                fn('glNamedFramebufferTexture',None,U,U,U,I)(fb,DEPTH,d.maps[0],0)
            else:
                fn('glNamedFramebufferTextureLayer',None,U,U,U,I,I)(fb,DEPTH,d.maps[0],0,i)
            fn('glNamedFramebufferDrawBuffer',None,U,U)(fb,0)
            fn('glNamedFramebufferReadBuffer',None,U,U)(fb,0)
            check(fn('glCheckNamedFramebufferStatus',U,U,U)(fb,FRAMEBUFFER)==0x8CD5,'page framebuffer')
        self.vaos = (U*2)()
        fn('glCreateVertexArrays',None,I,P)(2,self.vaos)
        self.vao = fn('glBindVertexArray',None,U)
        for indexed,vao in enumerate(self.vaos):
            self.vao(vao)
            fn('glBindBuffer',None,U,U)(ARRAY,self.mesh)
            for loc in (0,1):
                fn('glEnableVertexAttribArray',None,U)(loc)
                fn('glVertexAttribPointer',None,U,I,U,B,I,P)(loc,3,0x1406,0,24,12*loc)
            if indexed:
                fn('glBindBuffer',None,U,U)(ARRAY,self.jobs)
                fn('glEnableVertexAttribArray',None,U)(2)
                fn('glVertexAttribIPointer',None,U,I,U,I,P)(2,4,0x1405,32,0)
                fn('glVertexAttribDivisor',None,U,U)(2,1)
        self.at = fn('glVertexAttribI4ui',None,U,U,U,U,U)
        self.bind = fn('glBindFramebuffer',None,U,U)
        self.depth_fn = fn('glDepthFunc',None,U)
        self.write = fn('glDepthMask',None,B)
        self.clear = fn('glClearBufferfv',None,U,I,P)
        self.zero = F(0)
        self.draw = fn('glDrawArrays',None,U,I,I)
        self.instances = fn('glDrawArraysInstanced',None,U,I,I,I)
        fn('glViewport',None,I,I,I,I)(0,0,SIDE,SIDE)
        fn('glClipControl',None,U,U)(0x8CA1,0x935F)
        fn('glEnable',None,U)(0x0B71)
        for state in (0x0B44,0x0BE2,0x0BD0,0x0C11):
            fn('glDisable',None,U)(state)
        self.check_gl('setup')

    def check_gl(self,stage):
        code = self.dev.ctx['gl'].glGetError()
        check(code==0,stage,hex(code))

    def invalidation(self, stamps):
        # This resource belongs to demand, never to the page producer.
        self.dev.allocate(self.required,stamps.nbytes,stamps.ctypes.data,0x88E8)

    def geometry(self, solid, sheets):
        self.nsolid,self.ntint = len(solid),len(sheets)
        clear = [[-1,-1,0,0,0,0],[3,-1,0,0,0,0],[-1,3,0,0,0,0]]
        v = np.ascontiguousarray(clear+solid+sheets,np.float32)
        check(v.shape[1]==6 and not self.nsolid%3 and not self.ntint%3,'triangle stream')
        self.dev.allocate(self.mesh,v.nbytes,v.ctypes.data,0x88E8)

    def prepare(self, keys, stamps, slots=None):
        self.keys = tuple(keys)
        check(len(set(self.keys))==len(self.keys) and all(0<=k<30 for k in self.keys),'invalid jobs')
        self.address = {k:(LAYERS[k],FIRST[k]) if slots is None else (slots[k],2*slots[k])
                        for k in self.keys}
        if self.keys:
            check(len(set(self.address.values()))==len(self.keys) and
                  all(0<=layer<30 and 0<=first<59 for layer,first in self.address.values()),
                  'overlapping or invalid physical pages')
            rows = np.array([[k,*self.address[k],0,*REV[:2],stamps[k],0] for k in self.keys],np.uint32)
            self.dev.allocate(self.jobs,rows.nbytes,rows.ctypes.data,0x88E8)

    def submit(self, layered=None):
        # Select only a variant admitted and linked by this context.
        # Explicit modes keep the two paths independently testable.
        if layered is None:
            layered = self.layered
        check(not layered or self.layered, 'layered writer unavailable')
        n = len(self.keys)
        if not n:
            return
        d = self.dev
        # Order against previous sampling before recycling physical pages.
        d.barrier(IMAGE|SSBO)
        if self.ntint:
            d.use(self.reset)
            d.dispatch(SIDE//8,SIDE//8,n)
            d.barrier(IMAGE|SSBO)
        self.vao(self.vaos[layered])
        if layered:
            self.bind(FRAMEBUFFER,self.fbos[30])
            self.write(1)
            self.depth_fn(0x0207)  # ALWAYS, clear selected layers only
            d.use(self.clear_all)
            self.instances(4,0,3,n)
            self.depth_fn(0x0204)  # GREATER
            if self.nsolid:
                d.use(self.solid_all)
                self.instances(4,3,self.nsolid,n)
            if self.ntint:
                self.write(0)
                d.use(self.tint_all)
                self.instances(4,3+self.nsolid,self.ntint,n)
        else:
            self.depth_fn(0x0204)
            for k in self.keys:
                layer,first = self.address[k]
                self.at(2,k,layer,first,0)
                self.bind(FRAMEBUFFER,self.fbos[layer])
                self.write(1)
                self.clear(0x1801,0,C.byref(self.zero))
                if self.nsolid:
                    d.use(self.solid)
                    self.draw(4,3,self.nsolid)
                if self.ntint:
                    self.write(0)
                    d.use(self.tint)
                    self.draw(4,3+self.nsolid,self.ntint)
        self.bind(FRAMEBUFFER,0)
        d.barrier(SSBO)
        d.use(self.publish if self.ntint else self.opaque_only)
        d.dispatch(n,1,1)
        d.barrier(SSBO|FETCH|IMAGE)

    def snapshot(self):
        # Validation only, outside the build path and all timing queries.
        d = self.dev
        d.barrier(0x0300)
        pages = np.empty((30,4),np.uint32)
        d.read(d.buffers[0],0,pages.nbytes,pages.ctypes.data)
        get = d.ctx['fn']('glGetTextureImage',None,U,I,U,U,I,P)
        depth = np.empty((30,SIDE,SIDE),np.float32)
        tint = np.empty((60,SIDE,SIDE,4),np.uint16)
        get(d.maps[0],0,0x1902,0x1406,depth.nbytes,depth.ctypes.data)
        get(d.maps[1],0,0x1908,0x1403,tint.nbytes,tint.ctypes.data)
        self.check_gl('attachment readback')
        return pages,depth,tint

    def counters(self,slots=30):
        # Test-only readback. A depth-only submission may leave old values.
        self.dev.barrier(0x0200)
        values = np.empty((slots,SIDE,SIDE),np.uint32)
        self.dev.read(self.counts,0,values.nbytes,values.ctypes.data)
        self.check_gl('counter readback')
        return values
