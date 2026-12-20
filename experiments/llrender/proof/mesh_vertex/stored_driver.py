# SPDX-License-Identifier: GPL-3.0-or-later
"""GL 4.6 storage pages, indexed MDI and a fence-retired record ring."""
import ctypes as C
from pathlib import Path
import re
import subprocess

import numpy as np

from driver import Driver, FIELDS, require, I, U, P, S
from programs import precision_contract
import skin

HERE = Path(__file__).resolve().parent
WORK = HERE.parents[3]/'.fixture-tmp/m01/stored-driver'
PAGE = 16 << 20
Q = C.c_uint64
# Expected std430 member offsets and strides, also asserted in mesh_records.h.
LAYOUT = {
    'Placement': ([0,64,112,176,192],208),
    'Look': ([0,64,80,96,144,160],176),
    'View': ([0,64,128,192,256,320,384],432),
    'Mesh': ([0],16), 'Original': ([0,16],32), 'Shading': ([0,16,32],48)
}


def ring_library():
    WORK.mkdir(exist_ok=True,parents=True)
    include = HERE.parents[3]/'build-vc180-m1/packages/include'
    path = WORK/'record_ring.dll'
    subprocess.run(['cl','/nologo','/std:c++20','/O2','/LD','/EHsc','/W4','/WX','/wd4191',
                    '/I'+str(include), HERE/'record_ring.cpp','/Fe:'+str(path),'opengl32.lib'],
                   cwd=WORK, check=True)
    lib = C.CDLL(str(path))
    for f, ret, args in [(lib.open_ring,P,[I,P]),(lib.write_rows,I,[P,Q,U,P,P,P]),
                         (lib.submit,C.c_bool,[P,Q]),(lib.close_ring,C.c_bool,[P,Q]),
                         (lib.threshold,U,[])]:
        f.restype, f.argtypes = ret,args
    require(lib.threshold()==256, 'unexpected instance threshold')
    return lib


def verify_layout(ir, entry):
    position, = re.findall(r'Op(?:Member)?Decorate (%\S+(?: \d+)?) BuiltIn Position\b', ir)
    products = re.findall(r'(%\S+) = OpMatrixTimes(?:Vector|Matrix)\b', ir)
    require(f'Decorate {position} Invariant' in ir and len(products) >= 14 and
            all(f'OpDecorate {p} NoContraction' in ir for p in products), 'position precision')
    arrays = re.findall(r'(%\S+) = OpTypeRuntimeArray (%\S+)', ir)
    for name,(offsets,stride) in LAYOUT.items():
        if name == 'Shading' and entry == 'instance':
            continue
        a, t = next((a,t) for a,t in arrays if t.startswith('%'+name+'_'))
        actual = re.findall(rf'OpMemberDecorate {t} (\d+) Offset (\d+)',ir)
        require([(int(i),int(v)) for i,v in actual] == list(enumerate(offsets))
                and re.search(rf'OpDecorate {a} ArrayStride {stride}\b',ir),f'bad layout {name}')


def shader(entry,shadow):
    def run(*cmd):
        try:
            return subprocess.check_output(cmd,cwd=WORK,text=True,stderr=subprocess.STDOUT)
        except subprocess.CalledProcessError as e:
            raise RuntimeError(e.output) from e
    code = (HERE/'stored.slang').read_text(encoding='utf-8')
    if shadow:
        require(code.count('return o;')==1, 'shadow route')
        code = code.replace('return o;','float4 temp = o.clip; o.clip = o.shadow; o.shadow = temp; return o;')
    stem = entry+('_shadow' if shadow else '_main')
    (WORK/(stem+'.slang')).write_text(code,encoding='utf-8')
    run('slangc',stem+'.slang','-I',HERE,'-entry',entry,'-target','glsl','-profile','glsl_460',
        '-fp-mode','precise','-line-directive-mode','none','-o',stem+'.vert')
    code = (WORK/(stem+'.vert')).read_text(encoding='utf-8')
    require(code.startswith('#version 460\n') and 'gl_VertexIndex - gl_BaseVertex' in code and
            code.count('gl_VertexIndex')==code.count('gl_VertexIndex - gl_BaseVertex'),
            'expected a local vertex ID from Slang')
    # Both APIs include the indexed draw's base in the built-in ID. Keep
    # the subtraction, including for nonzero bases on the instanced path.
    header = re.match(r'#version 460\n(?:#extension [^\n]*\n)*',code).end()
    code = code[:header]+'invariant gl_Position;\nprecise gl_Position;\n'+code[header:]
    precision_contract(code)
    attrs = re.findall(r'layout\(location\s*=\s*(\d+)\)\s+in (vec4|uint) (\w+)_\d+;',code)
    expected = [('7','vec4','order_tint'),('8','vec4','order_glow'),('10','uint','order_placement')]
    if entry=='instance':
        expected += [(str(i),'vec4','v_'+name) for i,name in enumerate(('position','normal','tangent','weights','uv'))]
    require(sorted(attrs)==sorted(expected),f'wrong GL attribute mapping {attrs}')
    for target,flags in [('vulkan1.2',['-V','--target-env','vulkan1.2']),('opengl4.5',['-G'])]:
        if target == 'opengl4.5':
            code = code.replace('gl_VertexIndex','gl_VertexID')
        (WORK/(stem+'.vert')).write_text(code,encoding='utf-8',newline='\n')
        run('glslangValidator',*flags,'-S','vert',stem+'.vert','-o',stem+'.spv')
        run('spirv-val','--target-env',target,stem+'.spv')
        verify_layout(run('spirv-dis',stem+'.spv'),entry)
    return code


class Pages(Driver):
    def __init__(self,lib,coherent,shaders):
        super().__init__()
        self.limits = {}
        for key,token in [('vertex_storage_blocks',0x90D6),('storage_bindings',0x90DD)]:
            limit = I()
            self.fn('glGetIntegerv',None,U,P)(token,C.byref(limit))
            self.limits[key] = limit.value
        if min(self.limits.values())<10:
            super().close()
            raise RuntimeError(f'offline pull proof needs ten vertex SSBOs, got {self.limits}')
        self.lib = lib
        self.completed = 0
        self.page_sets, self.vaos, self.buffers = {}, {}, []
        self.shaders = shaders
        self.dynamic = U()
        self.ring = lib.open_ring(coherent,C.byref(self.dynamic))
        require(self.ring and self.dynamic.value,'record ring unavailable')
        self.writes = self.upload_bytes = self.submissions = 0
        self.palette = self.buffer(skin.palette())
        self.dummy = self.buffer(np.zeros(4,'f4'))
        for code in shaders.values():
            self.program(code)
        self.check('admission')

    def buffer(self,array=None):
        obj = U()
        self.fn('glCreateBuffers',None,I,P)(1,C.byref(obj))
        self.buffers.append(obj.value)
        n, data, flags = (PAGE,None,0x100) if array is None else (array.nbytes,array.ctypes.data,0)
        self.fn('glNamedBufferStorage',None,U,S,P,U)(obj,n,data,flags)
        return obj.value

    def install(self,r,pos,shade,weight,indices,original):
        key = (r.page,weight is not None,indices.itemsize)
        if key not in self.page_sets:
            self.page_sets[key] = {i:self.buffer() for i in
                                   ((3,4,5,7,9) if weight is not None else (3,4,5))}
        page = self.page_sets[key]
        for slot, data in [(3,indices),(4,pos),(5,shade),(7,weight),(9,original)]:
            if data is None:
                continue
            # A one-row NumPy view can be C-contiguous while retaining its
            # parent structure's stride. The GL page always uses packed rows.
            stride = {3:indices.itemsize,4:16,5:48,7:16,9:32}[slot]
            require(data.nbytes==stride*len(data),'incorrect stream width')
            offset = (r.index if slot==3 else r.vertex)*stride
            require(data.flags.c_contiguous and offset+data.nbytes<=PAGE, 'invalid page write')
            self.fn('glNamedBufferSubData',None,U,S,S,P)(page[slot],offset,data.nbytes,data.ctypes.data)
            self.writes += 1
            self.upload_bytes += data.nbytes
        self.check('mesh publication')

    def vao(self,rigged,pull):
        key = (rigged,pull)
        if key not in self.vaos:
            fn, obj = self.fn,U()
            fn('glCreateVertexArrays',None,I,P)(1,C.byref(obj))
            self.vaos[key] = obj.value
            def attribute(i,b,offset,byte=False):
                fn('glEnableVertexArrayAttrib',None,U,U)(obj,i)
                fn('glVertexArrayAttribBinding',None,U,U,U)(obj,i,b)
                if i==10:
                    fn('glVertexArrayAttribIFormat',None,U,U,I,U,U)(obj,i,1,0x1405,offset)
                else:
                    fn('glVertexArrayAttribFormat',None,U,U,I,U,C.c_ubyte,U)(
                        obj,i,4,0x1401 if byte else 0x1406,byte,offset)
            if not pull:
                attribute(0,0,0)
                attribute(1,1,0)
                attribute(2,1,16)
                attribute(4,1,32)
                if rigged:
                    attribute(3,2,0)
            attribute(7,3,0,True)
            attribute(8,3,4,True)
            attribute(10,4,0)
            for i in (3,4):
                fn('glVertexArrayBindingDivisor',None,U,U,U)(obj,i,1)
        return self.vaos[key]

    def submit(self,batch,kind,shadow,serial):
        fn = self.fn
        page = self.page_sets[batch.key]
        _,rigged,width = batch.key
        pull = kind=='pull'
        self.ctx['use'](self.program(self.shaders[kind,shadow]))
        vao = self.vao(rigged,pull)
        fn('glBindVertexArray',None,U)(vao)
        fn('glVertexArrayElementBuffer',None,U,U)(vao,page[3])
        bind = fn('glBindBufferBase',None,U,U,U)
        for i in (4,5,7,9):
            bind(0x90D2,i,page.get(i,self.dummy))
        bind(0x90D2,6,self.palette)
        stream = fn('glVertexArrayVertexBuffer',None,U,U,U,S,I)
        if not pull:
            stream(vao,0,page[4],0,16)
            stream(vao,1,page[5],0,48)
            if rigged:
                stream(vao,2,page[7],0,16)
        commands = batch.commands[kind]
        # Preserve the driver's RGBA8 normalization. Rebuild this compact
        # pair in draw order even when a view reorders the same placements.
        look_ids = batch.placement[batch.order[1:],12,1].view('u4')
        colors = np.zeros((len(batch.order),2),'u4')
        colors[1:] = batch.look[look_ids,9,:2].view('u4')
        arrays = [batch.view,batch.placement,batch.look,batch.mesh,batch.bump,batch.order,colors,commands]
        n = len(arrays)
        require(all(a.flags.c_contiguous and a.nbytes for a in arrays), 'record data')
        offsets = (S*n)()
        result = self.lib.write_rows(self.ring,self.completed,n,(P*n)(*(a.ctypes.data for a in arrays)),
                                     (S*n)(*(a.nbytes for a in arrays)),offsets)
        require(result==1,'ring write failed')
        for j,i in enumerate((0,1,2,3,8)):
            fn('glBindBufferRange',None,U,U,U,S,S)(0x90D2,i,self.dynamic,offsets[j],arrays[j].nbytes)
        stream(vao,3,self.dynamic,offsets[6],8)
        stream(vao,4,self.dynamic,offsets[5],4)
        fn('glBindBuffer',None,U,U)(0x8F3F,self.dynamic)
        target = np.full((len(batch.indices),len(FIELDS),4),np.nan,'f4')
        feedback = self.buffer(target)
        bind(0x8C8E,0,feedback)
        self.check('page and record setup')
        fn('glEnable',None,U)(0x8C89)
        fn('glBeginTransformFeedback',None,U)(0)
        fn('glMultiDrawElementsIndirect',None,U,U,P,I,I)(
            0,0x1403 if width==2 else 0x1405,offsets[-1],len(commands),20)
        fn('glEndTransformFeedback',None)()
        fn('glDisable',None,U)(0x8C89)
        self.check('draw')
        fence = fn('glFenceSync',P,U,U)(0x9117,0)
        require(fence and self.lib.submit(self.ring,serial), 'missing fence')
        # A blocking readback is deliberate in this offline proof. Only a
        # signaled fence advances the allocator and the transient ring.
        try:
            fn('glGetNamedBufferSubData',None,U,S,S,P)(feedback,0,target.nbytes,target.ctypes.data)
            status = fn('glClientWaitSync',U,P,U,Q)(fence,1,1_000_000_000)
            require(status in (0x911A,0x911C),'unretired feedback')
            self.completed = serial
            self.submissions += 1
        finally:
            fn('glDeleteSync',None,P)(fence)
            fn('glDeleteBuffers',None,I,P)(1,C.byref(U(self.buffers.pop())))
        self.check('feedback')
        require(np.isfinite(target).all(),'invalid result or unwritten lane')
        if shadow:
            target[:,[0,9]] = target[:,[9,0]]
        return target

    def close(self):
        try:
            self.fn('glFinish',None)()
            ok = self.lib.close_ring(self.ring,self.completed)
            for objs,func in [(list(self.vaos.values()),'glDeleteVertexArrays'),(self.buffers,'glDeleteBuffers')]:
                self.fn(func,None,I,P)(len(objs),(U*len(objs))(*objs))
            self.check('page release')
            require(ok,'record retirement failed')
        finally:
            super().close()
