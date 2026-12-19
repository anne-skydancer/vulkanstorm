# SPDX-License-Identifier: GPL-3.0-or-later
"""Raster-only GL implementation of the guarded point page proof."""
import ctypes as C
from collections import defaultdict
import math
from pathlib import Path
import tempfile
import time

import numpy as np

from avatar_test import fixture
from point_area import disk
from point_quality import Camera, Study, FACES, EMITTER, GUARD, H, W, NEAR, TMP, Z
from point_residency import PAGE_COUNT
from replay import require, sha
from room_gpu import U, I, P, FRAMEBUFFER, DEPTH_TEST, BLEND, ELAPSED, FLOAT, UINT, SAMPLES
from transmission_test import build

PAGE = 128
SIDE = 1024
PITCH = PAGE+2*GUARD
SCISSOR = 0x0C11


def physical(slot):
    # First six slots are reserved for the current lamp's roots.
    return (slot%25)*PITCH, (slot//25)*PITCH


def cell(key):
    return key%8*PAGE, key//8%8*PAGE


def dense(face):
    # Separate full-face control in the same allocation. Overwrites the
    # fine slots. Compare readbacks only after the relevant draws.
    return face%3*(SIDE+2*GUARD), face//3*(SIDE+2*GUARD)+PITCH


class Virtual(Study):
    def __init__(self,width,height):
        size = SIDE+2*GUARD
        super().__init__(max(size,width),max(size,height))

    def _open(self,src):
        super()._open(src)
        # Fail if the shared room harness ever routes through tiled lighting.
        def forbidden(*_):
            raise RuntimeError('unexpected compute dispatch')
        self.dispatch = forbidden
        self.timings = defaultdict(list)
        fn = self.ctx['fn']
        self.scissor = fn('glScissor',None,I,I,I,I)
        self.copy = fn('glCopyImageSubData',None,U,U,I,I,I,I,U,U,I,I,I,I,I,I,I)
        self.blend = fn('glBlendFunc',None,U,U)
        self.rgba = U()
        fn('glCreateTextures',None,U,I,P)(0x0DE1,1,C.byref(self.rgba))
        fn('glTextureStorage2D',None,U,I,U,I,I)(self.rgba,1,0x8814,W,H)
        self.attach = fn('glNamedFramebufferTexture',None,U,U,U,I)
        self.data = np.zeros((451,4),np.float32)
        self.data[3:21,:3] = [axis for look,left,up in FACES for axis in (look,-left,up)]
        for f in range(6):
            self.data[405+f,:2] = np.add(physical(f),GUARD)
        self.data[411:427,:2] = disk(1.,16)
        self.data[427:,:2] = disk(1.,24)
        with tempfile.TemporaryDirectory(dir=TMP) as scratch:
            def stage(name,slots,vert=False):
                source = build(Path(scratch),'point_virtual.slang',name,slots,
                               'vert' if vert else 'frag',first_zero=vert)
                self.info['glsl_sha256'][name] = sha(source.encode())
                return (0x8B31 if vert else 0x8B30,source)
            link = self.ctx['program']
            self.vote = link([stage('vote',[1,5],True),stage('countVote',[])])
            self.resolve = link([(0x8B31,fixture()[0]),stage('visibility',[0,1,5])])
        self._check('virtual setup')

    def configure(self,relative,far,radius=EMITTER,normal=Z):
        self.data[0] = [*relative,far]
        self.data[1] = [NEAR,radius,W,H]
        self.data[2,:3] = normal

    def _target(self,program,texture,width,height):
        self.bind(FRAMEBUFFER,self.result_fb)
        self.attach(self.result_fb,0x8CE0,texture,0)
        self.disable(DEPTH_TEST)
        self.viewport(0,0,width,height)
        self.use(program)
        self._put(SAMPLES,self.data)

    def _elapsed(self,name):
        ns = C.c_uint64()
        self.timer(self.query,0x8866,C.byref(ns))
        self.timings[name+'_gpu_ms'].append(ns.value/1e6)
        self._check(name)

    def demand(self):
        self._target(self.vote,self.output,PAGE_COUNT,1)
        self.enable(BLEND)
        self.blend(1,1)
        self.begin(ELAPSED,self.query)
        self.clear(0x1800,0,(C.c_float*4)())
        self.triangle(0,0,3*W*H)  # GL_POINTS
        self.end(ELAPSED)
        self.disable(BLEND)
        votes = np.empty(PAGE_COUNT,np.float32)
        start = time.perf_counter_ns()
        self.subread(self.output,0,0,0,0,PAGE_COUNT,1,1,0x1903,FLOAT,votes.nbytes,votes.ctypes.data)
        self.timings['votes_sync_cpu_ms'].append((time.perf_counter_ns()-start)/1e6)
        self._elapsed('votes')
        require(votes.min()>=0 and votes.sum()<=3*W*H and np.all(votes==votes.astype(int)),'vote counts')
        return {int(i):int(votes[i]) for i in np.flatnonzero(votes)}

    def raster(self,light,far,mode,draw=None,*,root_slot=0):
        require(mode in ('roots','dense','sparse'),'grid type')
        n = PAGE if mode=='roots' else SIDE
        size = n+2*GUARD
        self.width = self.height = size
        self.bind(FRAMEBUFFER,self.scene_fb)
        self.viewport(0,0,size,size)
        self.enable(DEPTH_TEST)
        self.enable(SCISSOR)
        self.use(self.draw)
        groups = defaultdict(list)
        if mode=='sparse':
            require(len(set(draw.values()))==len(draw),'aliased physical slots')
            for k,slot in sorted(draw.items()):
                require(0<=k<PAGE_COUNT and 0<=slot<PAGE_COUNT,'page bounds')
                groups[k//64].append((*physical(slot+6),*cell(k),PITCH))
        else:
            for f in range(6):
                origin = physical(root_slot+f) if mode=='roots' else dense(f)
                groups[f].append((*origin,0,0,size))
        self.begin(ELAPSED,self.query)
        for f,rects in groups.items():
            cam = Camera(light,*FACES[f],2*math.atan(size/n),NEAR,far)
            stats = self._view(cam,[])
            require(stats['opaque'] and not stats['blended'],'solid depth only')
            for x,y,u,v,pitch in rects:
                # Anchor the viewport. Physical placement must not change
                # subpixel rounding or the derivatives of a thin edge.
                self.scissor(u,v,pitch,pitch)
                self.clear(0x1801,0,C.byref(C.c_float(0)))
                self.elements(4,UINT,0,stats['opaque'],0)
                self.copy(self.targets[1],0x0DE1,0,u,v,0,self.atlas,0x0DE1,0,x,y,0,pitch,pitch,1)
        self.end(ELAPSED)
        self.disable(SCISSOR)
        self._elapsed(mode)
        if mode=='roots':
            for f in range(6):
                self.data[405+f,:2] = np.add(physical(root_slot+f),GUARD)

    def shade(self,mapping=None,weights=None):
        self.data[21:405] = 0
        if mapping is None:
            for k in range(PAGE_COUNT):
                x,y = dense(k//64)
                self.data[21+k] = x+GUARD,y+GUARD,1,0
        else:
            for k,slot in mapping.items():
                x,y = physical(slot+6)
                u,v = cell(k)
                w = 1 if weights is None else weights[k]
                require(0<=w<=1,'invalid grid blend')
                self.data[21+k] = x+GUARD-u,y+GUARD-v,w,0
        self._target(self.resolve,self.rgba,W,H)
        self.begin(ELAPSED,self.query)
        self.triangle(4,0,3)
        self.end(ELAPSED)
        out = np.empty((H,W,4),np.float32)
        self.texture_read(self.rgba,0,0x1908,FLOAT,out.nbytes,out.ctypes.data)
        self._elapsed('resolve')
        require(np.isfinite(out).all() and out.min()>=-1 and out.max()<1.00001,'invalid visibility')
        return out
