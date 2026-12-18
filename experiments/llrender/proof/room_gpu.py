# SPDX-License-Identifier: GPL-3.0-or-later
"""Headless GL 4.6 room replay. All GL work stays on the owning thread.

The decoder supplies validated local indices, palettes and normalized skin
weights. Positions and lights are projected relative to the chosen eye.
Output is straight, top-left RGBA8 sRGB over an opaque background. D32F
contains reversed opaque/masked depth. Blended faces leave it untouched.
"""
import ctypes as C
import hashlib
import math
import os
import runpy
import tempfile
import threading
import time
from pathlib import Path
from unittest.mock import patch

import numpy as np

from transmission_test import REPO, build
from vectors import check
from room import VERTEX


U,I,B,P,S = C.c_uint,C.c_int,C.c_ubyte,C.c_void_p,C.c_ssize_t
SSBO, INDIRECT = 0x90D2,0x8F3F
FLOAT,UINT = 0x1406,0x1405
FRAMEBUFFER,DEPTH,COLOUR = 0x8D40,0x8D00,0x8CE0
DEPTH_TEST, BLEND, DISCARD = 0x0B71,0x0BE2,0x8C89
ELAPSED = 0x88BF
# The first six slots match the descriptor bindings in room.slang.
FRAME,PALETTE,MATERIAL,LIGHTS,MASKS,SAMPLES,VERTICES,INSTANCES,INDICES,COMMANDS,SERIAL = range(11)
TEXELS, TEXTURE_LIMIT = 64,1024


def compile_room():
    scratch = REPO/'.fixture-tmp/m01'
    scratch.mkdir(parents=True,exist_ok=True)
    env = dict(TEMP=str(scratch),TMP=str(scratch))
    stages = [('vert','roomVertex',[0,1,2]),('frag','roomPixel',[0,2,3,4,6]),
              ('comp','cullLights',[0,3,4]),('vert','inspectPose',[1,5])]
    with patch.dict(os.environ,env), tempfile.TemporaryDirectory(dir=scratch) as work:
        return {name:build(Path(work),'room.slang',name,slots,stage) for stage,name,slots in stages}


def offsets(counts):
    return np.cumsum(counts,dtype=np.int64)-counts


class Renderer:
    """One private WGL context. Reuse for the whole replay, then close it."""
    def __init__(self,width,height):
        self.width,self.height = int(width),int(height)
        check(min(self.width,self.height)>0,'invalid framebuffer')
        src = compile_room()
        self.owner = threading.get_ident()
        with patch('sys.argv',['gl_test_context.py']):
            self.ctx = runpy.run_path(str(REPO/'scripts/perf/gl_test_context.py'))
        try:
            self._open(src)
        except BaseException:
            self.close()
            raise

    def _open(self,src):
        self.prepared = None
        ctx = self.ctx
        fn = ctx['fn']
        self.info = dict(device=ctx['get_string'](0x1F01).decode(),
                         gl=ctx['get_string'](0x1F02).decode(),
                         glsl_sha256={k:hashlib.sha256(v.encode()).hexdigest() for k,v in src.items()})
        self.draw = ctx['program']([(0x8B31,src['roomVertex']),(0x8B30,src['roomPixel'])])
        self.inspect = ctx['program']([(0x8B31,src['inspectPose'])])
        self.cull = ctx['program']([(0x91B9,src['cullLights'])])
        self.use = ctx['use']
        amount = C.c_int64()
        fn('glGetInteger64v',None,U,P)(0x90DE,C.byref(amount))
        self.block_limit = amount.value
        self.buffers = (U*11)()
        fn('glCreateBuffers',None,I,P)(len(self.buffers),self.buffers)
        for k in range(6):
            fn('glBindBufferBase',None,U,U,U)(SSBO,k,self.buffers[k])
        fn('glBindBuffer',None,U,U)(INDIRECT,self.buffers[COMMANDS])
        self.allocate = fn('glNamedBufferData',None,U,S,P,U)
        self.subdata = fn('glNamedBufferSubData',None,U,S,S,P)
        self.read = fn('glGetNamedBufferSubData',None,U,S,S,P)
        self.dispatch = fn('glDispatchCompute',None,U,U,U)
        self.barrier = fn('glMemoryBarrier',None,U)
        self.elements = fn('glMultiDrawElementsIndirect',None,U,U,P,I,I)
        self.arrays = fn('glMultiDrawArraysIndirect',None,U,P,I,I)
        self.enable = fn('glEnable',None,U)
        self.disable = fn('glDisable',None,U)
        self.write = fn('glDepthMask',None,B)
        self.clear = fn('glClearBufferfv',None,U,I,P)
        self.texture_read = fn('glGetTextureImage',None,U,I,U,U,I,P)
        self.albedo = U()
        self.layers = 0
        self.streams = {}

        vao = U()
        fn('glCreateVertexArrays',None,I,P)(1,C.byref(vao))
        fn('glBindVertexArray',None,U)(vao)
        self.vao = vao.value
        for binding,(slot,stride) in enumerate([(VERTICES,64),(INSTANCES,8),(SERIAL,4)]):
            fn('glVertexArrayVertexBuffer',None,U,U,U,S,I)(vao,binding,self.buffers[slot],0,stride)
        fn('glVertexArrayBindingDivisor',None,U,U,U)(vao,1,1)
        fn('glVertexArrayElementBuffer',None,U,U)(vao,self.buffers[INDICES])
        self.enable_attribute = fn('glEnableVertexArrayAttrib',None,U,U)
        self.disable_attribute = fn('glDisableVertexArrayAttrib',None,U,U)
        attrs = [(0,3,FLOAT,0),(0,3,FLOAT,12),(0,2,FLOAT,24),(0,4,UINT,32),
                 (0,4,FLOAT,48),(1,2,UINT,0),(2,1,UINT,0)]
        for loc,(binding,count,kind,offset) in enumerate(attrs):
            if loc!=6:
                self.enable_attribute(vao,loc)
            fn('glVertexArrayAttribBinding',None,U,U,U)(vao,loc,binding)
            if kind==UINT:
                fn('glVertexArrayAttribIFormat',None,U,U,I,U,U)(vao,loc,count,kind,offset)
            else:
                fn('glVertexArrayAttribFormat',None,U,U,I,U,B,U)(vao,loc,count,kind,0,offset)

        fb = U()
        fn('glCreateFramebuffers',None,I,P)(1,C.byref(fb))
        self.targets = (U*2)()
        fn('glCreateTextures',None,U,I,P)(0x0DE1,2,self.targets)
        for t,fmt,where in zip(self.targets,[0x8C43,0x8CAC],[COLOUR,DEPTH]):
            fn('glTextureStorage2D',None,U,I,U,I,I)(t,1,fmt,self.width,self.height)
            fn('glNamedFramebufferTexture',None,U,U,U,I)(fb,where,t,0)
        check(fn('glCheckNamedFramebufferStatus',U,U,U)(fb,FRAMEBUFFER)==0x8CD5,'room framebuffer')
        fn('glBindFramebuffer',None,U,U)(FRAMEBUFFER,fb)
        fn('glViewport',None,I,I,I,I)(0,0,self.width,self.height)
        fn('glClipControl',None,U,U)(0x8CA1,0x935F)  # lower left, zero to one
        fn('glDepthFunc',None,U)(0x0204)  # GREATER
        fn('glBlendFuncSeparate',None,U,U,U,U)(0x0302,0x0303,1,0x0303)
        self.enable(DEPTH_TEST)
        self.enable(0x8DB9)  # GL_FRAMEBUFFER_SRGB, hardware linear blending
        self.disable(0x0BD0)  # DITHER
        self.query = U()
        fn('glGenQueries',None,I,P)(1,C.byref(self.query))
        self.begin = fn('glBeginQuery',None,U,U)
        self.end = fn('glEndQuery',None,U)
        self.timer = fn('glGetQueryObjectui64v',None,U,U,P)
        self._check('opening renderer')

    def _active(self):
        check(self.ctx and threading.get_ident()==self.owner,'invalid GL context owner')

    def _check(self,stage):
        code = self.ctx['gl'].glGetError()
        check(code==0,stage,hex(code))

    def close(self):
        if self.ctx:
            self._active()
            ctx = self.ctx
            gl = ctx['gl']
            gl.wglMakeCurrent(None,None)
            gl.wglDeleteContext(ctx['context'])
            ctx['user'].ReleaseDC(ctx['window'],ctx['hdc'])
            ctx['user'].DestroyWindow(ctx['window'])
            self.prepared = None
            self.ctx = None

    def __enter__(self):
        return self

    def __exit__(self,*_):
        self.close()

    def _store(self,slot,n,pointer=None):
        check(slot>SAMPLES or n<=self.block_limit,'room shader storage limit',slot,n,self.block_limit)
        self.allocate(self.buffers[slot],max(16,n) if pointer is None else n,pointer,0x88E0)

    def _put(self,slot,array):
        array = np.ascontiguousarray(array)
        check(array.nbytes>0,'empty data store')
        self._store(slot,array.nbytes,array.ctypes.data)

    def _stream(self,slot,arrays,bytes_total):
        # A previous replay/readback has completed before this single-thread
        # renderer reuses storage. A new pose or material alone must not
        # retransmit vertex/index data. Invalidate first on any exception.
        old_size,old = self.streams.pop(slot,(0,{}))
        if bytes_total!=old_size:
            self._store(slot,bytes_total)
            old = {}
        blocks = {}
        written = 0
        start = offset = size = 0
        for i,a in enumerate(arrays):
            size += a.nbytes
            if size>=2*1024*1024 or i+1==len(arrays):
                block = np.concatenate(arrays[start:i+1])
                check(block.nbytes==size,'unexpected mesh stride')
                stamp = (size,hashlib.sha256(block).digest())
                if old.get(offset)!=stamp:
                    self.subdata(self.buffers[slot],offset,size,block.ctypes.data)
                    written += size
                blocks[offset] = stamp
                offset += size
                start = i+1
                size = 0
        check(offset==bytes_total,'incomplete mesh stream')
        self._check('staging geometry')
        self.streams[slot] = (bytes_total,blocks)
        return written

    def _geometry(self,parts,streams=None):
        self.prepared = None
        vertices = [p.vertices for p in (parts if streams is None else streams)]
        palettes = [p.palette for p in parts]
        check(all(a.ndim==1 and a.dtype==VERTEX and len(a) for a in vertices),'bad vertex format')
        check(all(a.ndim==3 and a.shape[1:]==(4,4) and len(a) for a in palettes),'bad palette')
        counts = np.fromiter(map(len,vertices),np.int64)
        n = int(counts.sum())
        check(n<=0x7fffffff,'too many room vertices')
        self.vertex_bytes = self._stream(VERTICES,vertices,n*64)
        starts = offsets(np.fromiter(map(len,palettes),np.int64))
        instances = np.column_stack((np.arange(len(parts)),starts)).astype(np.uint32)
        self._put(INSTANCES,instances)
        return counts,np.concatenate(palettes)[:,:3]

    def _pose(self,matrices,eye):
        # Keep the original translations intact between views. Rebase in
        # double precision, including when a camera crosses a region edge.
        rows = np.array(matrices,dtype=np.float32,order='C',copy=True)
        rows[:,:,3] = matrices[:,:,3].astype(np.float64)-np.asarray(eye,np.float64)
        self._put(PALETTE,rows)

    def positions(self,parts,eye=(0,0,0)):
        """Return eye-relative GPU positions, replacing any prepared scene."""
        self._active()
        if not parts:
            return np.empty((0,3),np.float32)
        counts,matrices = self._geometry(parts)
        self._pose(matrices,eye)
        n = int(counts.sum())
        self._store(SAMPLES,n*16)
        self._put(SERIAL,np.arange(n,dtype=np.uint32))
        cmd = np.column_stack((counts,np.ones_like(counts),offsets(counts),np.arange(len(parts))))
        self._put(COMMANDS,cmd.astype(np.uint32))
        self.use(self.inspect)
        self.enable_attribute(self.vao,6)
        self.enable(DISCARD)
        self.arrays(0,0,len(cmd),0)
        self.disable(DISCARD)
        self.disable_attribute(self.vao,6)
        self.barrier(0x0200)  # GL_BUFFER_UPDATE_BARRIER_BIT
        result = np.empty((n,4),np.float32)
        self.read(self.buffers[SAMPLES],0,result.nbytes,result.ctypes.data)
        self._check('pose readback')
        check(np.all(result[:,3]==1) and np.isfinite(result).all(),'invalid pose samples')
        return result[:,:3].copy()

    def _textures(self,images):
        # Array layer zero is opaque white. Missing textures retain the
        # original material factors without consulting viewer assets.
        n = len(images)+1
        if n==self.layers==1:
            return
        fn = self.ctx['fn']
        if n!=self.layers:
            if self.layers:
                fn('glDeleteTextures',None,I,P)(1,C.byref(self.albedo))
            fn('glCreateTextures',None,U,I,P)(0x8C1A,1,C.byref(self.albedo))
            fn('glTextureStorage3D',None,U,I,U,I,I,I)(
                self.albedo,TEXELS.bit_length(),0x8C43,TEXELS,TEXELS,n)
            parameter = fn('glTextureParameteri',None,U,U,I)
            parameter(self.albedo,0x2801,0x2703)  # LINEAR_MIPMAP_LINEAR
            parameter(self.albedo,0x2800,0x2601)  # LINEAR
            for axis in (0x2802,0x2803):
                parameter(self.albedo,axis,0x2901)  # REPEAT
            fn('glBindTextureUnit',None,U,U)(6,self.albedo)
            self.layers = n
        stack = np.empty((n,TEXELS,TEXELS,4),np.uint8)
        stack[0].fill(255)
        for layer,image in enumerate(images,1):
            stack[layer] = image
        fn('glTextureSubImage3D',None,U,I,I,I,I,I,I,I,U,U,P)(
            self.albedo,0,0,0,0,TEXELS,TEXELS,n,0x1908,0x1401,stack.ctypes.data)
        fn('glGenerateTextureMipmap',None,U)(self.albedo)

    def _materials(self,parts):
        images,layers,rows = [],{},[]
        textured = pbr_count = missing = 0
        for part in parts:
            s = part.material
            token = getattr(s,'texture',0)
            pixels = getattr(s,'pixels',None)
            pbr = bool(getattr(s,'pbr',False))
            layer = 0
            if pixels is None:
                missing += int(token!=0)
            else:
                check(token>0 and pixels.shape==(TEXELS,TEXELS,4) and pixels.dtype==np.uint8,
                      'invalid base texture')
                if token not in layers:
                    check(len(images)<TEXTURE_LIMIT,'base texture limit exceeded')
                    images.append(pixels)
                    layers[token] = len(images)
                layer = layers[token]
                check(images[layer-1] is pixels or np.array_equal(images[layer-1],pixels),
                      'conflicting images for one texture token')
                textured += 1
                pbr_count += int(pbr)
            sx,sy,tx,ty,angle = getattr(s,'uv',(1,1,0,0,0))
            rows.append((*s.base,*s.emissive,s.roughness,s.metallic,s.cutoff,s.alpha,s.flags,
                         sx,sy,tx,ty,angle,layer,pbr,0))
        params = np.asarray(rows,np.float32)
        self._put(MATERIAL,params)
        self._textures(images)
        return params,dict(textures=len(images),textured_parts=textured,
                           missing_texture_parts=missing,pbr_textured_parts=pbr_count)

    def prepare(self,parts,*,share=False):
        """Stage a copied pose, geometry and materials for repeated views."""
        self._active()
        start = time.perf_counter_ns()
        check(len(parts)>0,'no geometry to replay')
        # Preserve per-draw order, palette and material even when distinct
        # v1/v2 records have the same bytes. Compare both streams on a hit.
        if share:
            streams,lookup = [],{}
            mapping = np.empty(len(parts),np.int64)
            for i,p in enumerate(parts):
                h = hashlib.sha256(p.vertices)
                h.update(p.indices)
                key = (len(p.vertices),len(p.indices),h.digest())
                idx = lookup.setdefault(key,len(streams))
                if idx==len(streams):
                    streams.append(p)
                else:
                    old = streams[idx]
                    check((p.vertices is old.vertices and p.indices is old.indices) or
                          (np.array_equal(p.vertices.view('u1'),old.vertices.view('u1')) and
                           np.array_equal(p.indices,old.indices)),'inconsistent stream digest')
                mapping[i] = idx
        else:
            streams = parts
            mapping = np.arange(len(parts))
        counts,matrices = self._geometry(parts,streams)
        indices = [p.indices for p in streams]
        check(all(a.ndim==1 and a.dtype==np.uint32 and len(a)%3==0 for a in indices),'bad indices')
        sizes = np.fromiter(map(len,indices),np.int64)
        count = int(sizes.sum())
        check(count<=0xffffffff,'too many room indices')
        index_bytes = self._stream(INDICES,indices,4*count)

        params,texture_counts = self._materials(parts)
        cmd = np.column_stack((sizes[mapping],np.ones(len(parts),np.int64),
                               offsets(sizes)[mapping],offsets(counts)[mapping],
                               np.arange(len(parts)))).astype(np.uint32)
        blend = params[:,10]==1
        opaque = np.flatnonzero(~blend)
        alpha = np.flatnonzero(blend)
        centres = np.asarray([parts[i].center for i in alpha],np.float64)
        counts = dict(texture_counts,vertices=int(counts[mapping].sum()),triangles=int(sizes[mapping].sum())//3,
                      unique_streams=len(streams),resident_geometry_bytes=int(counts.sum())*64+4*count,
                      opaque=len(opaque),
                      vertex_bytes_written=self.vertex_bytes,index_bytes_written=index_bytes,
                      blended=len(alpha),unknown_alpha=int(np.count_nonzero(params[:,10]==3)),
                      draw_calls=int(bool(len(opaque)))+int(bool(len(alpha))))
        self._check('staging room')
        self.palette_sizes = tuple(len(p.palette) for p in parts)
        self.prepared = matrices,cmd,opaque,alpha,centres,counts
        return (time.perf_counter_ns()-start)/1e6

    def repose(self,palettes,centres):
        """Replace only the ordered poses and face centres of the prepared meshes."""
        self._active()
        check(self.prepared is not None,'no staged geometry')
        start = time.perf_counter_ns()
        _,cmd,opaque,alpha,_,counts = self.prepared
        check(tuple(map(len,palettes))==self.palette_sizes and len(centres)==len(cmd),
              'changed skin layout requires full preparation')
        matrices = np.concatenate(palettes)
        check(matrices.shape[1:]==(4,4) and np.isfinite(matrices).all() and
              np.all(matrices[:,3,:]==[0,0,0,1]),'invalid pose update')
        sort = np.asarray([centres[i] for i in alpha],np.float64)
        check(not len(alpha) or (sort.shape==(len(alpha),3) and np.isfinite(sort).all()),
              'invalid transparency centres')
        self.prepared = (matrices[:,:3],cmd,opaque,alpha,sort,
                         dict(counts,vertex_bytes_written=0,index_bytes_written=0))
        return (time.perf_counter_ns()-start)/1e6

    def _view(self,camera,lights):
        check(self.prepared is not None,'prepare a scene before replay')
        matrices,cmd,opaque,alpha,centres,counts = self.prepared
        eye = np.asarray(camera.eye,np.float64)
        self._pose(matrices,eye)
        if len(alpha):
            depth = (centres-eye) @ np.asarray(camera.at,np.float64)
            alpha = alpha[np.argsort(-depth,kind='stable')]
        self._put(COMMANDS,cmd[np.concatenate((opaque,alpha))])

        aspect = self.width/self.height
        check(0<camera.fov<math.pi and 0<camera.near<camera.far,'invalid camera')
        half = math.tan(.5*camera.fov)
        frame = np.array([[*camera.at,camera.near], [*(-np.asarray(camera.left)),half*aspect],
                          [*camera.up,half],[self.width,self.height,camera.far,len(lights)]],np.float32)
        self._put(FRAME,frame)
        words = (len(lights)+31)//32
        if words:
            data = np.asarray([[*l.position,l.radius,*l.color,0.] for l in lights],np.float64)
            data[:,:3] -= eye
            check(np.isfinite(data).all() and np.all(data[:,3]>0),'invalid point light')
            self._put(LIGHTS,data.astype(np.float32))
        else:
            self._store(LIGHTS,16)
        w,h = (self.width+15)//16,(self.height+15)//16
        check(words<=65535,'too many light words')
        self._store(MASKS,w*h*words*4)
        return dict(counts,lights=len(lights),light_words=words)

    def render(self,parts,camera,lights):
        """Stage a new snapshot and render one view, including upload cost."""
        upload = self.prepare(parts)
        rgba,depth,stats = self.replay(camera,lights)
        stats['prepare_upload_ms'] += upload
        return rgba,depth,stats

    def replay(self,camera,lights):
        """Return top-left RGBA, reversed opaque depth and JSON-ready counters.

        gpu_ms covers clear, tile classification and draws. It excludes
        upload, readback and host preparation. No viewer timing is inferred.
        """
        self._active()
        start = time.perf_counter_ns()
        stats = self._view(camera,lights)
        stats['prepare_upload_ms'] = (time.perf_counter_ns()-start)/1e6
        self.begin(ELAPSED,self.query)
        self.write(1)
        self.disable(BLEND)
        self.clear(0x1800,0,C.byref((C.c_float*4)(.021,.030,.049,1)))
        self.clear(0x1801,0,C.byref(C.c_float(0)))
        if stats['light_words']:
            self.use(self.cull)
            self.dispatch((self.width+127)//128,(self.height+127)//128,stats['light_words'])
            self.barrier(0x2000)
        self.use(self.draw)
        if stats['opaque']:
            self.elements(4,UINT,0,stats['opaque'],0)
        if stats['blended']:
            self.enable(BLEND)
            self.write(0)
            self.elements(4,UINT,20*stats['opaque'],stats['blended'],0)
        self.end(ELAPSED)
        rgba = np.empty((self.height,self.width,4),np.uint8)
        depth = np.empty((self.height,self.width),np.float32)
        self.texture_read(self.targets[0],0,0x1908,0x1401,rgba.nbytes,rgba.ctypes.data)
        self.texture_read(self.targets[1],0,0x1902,FLOAT,depth.nbytes,depth.ctypes.data)
        ns = C.c_uint64()
        self.timer(self.query,0x8866,C.byref(ns))
        stats['gpu_ms'] = ns.value/1e6
        self._check('room raster')
        return rgba[::-1].copy(),depth[::-1].copy(),stats
