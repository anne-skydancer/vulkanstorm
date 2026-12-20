# SPDX-License-Identifier: GPL-3.0-or-later
"""Build and run the offline mesh store. All offsets are elements within a page."""
import ctypes as c
from itertools import count
from operator import index
import os
from pathlib import Path
import shutil
import subprocess

import numpy as np

HERE = Path(__file__).resolve().parent
SCRATCH = HERE.parents[3]/'.fixture-tmp/m01'
EPOCHS = count(1)
U, Q, P = c.c_uint32, c.c_uint64, c.c_void_p


class Geometry(c.Structure):
    _fields_ = ([('asset', c.c_uint8*16), ('revision', Q)] +
                [(s,U) for s in ('lod','face','vertices','indices','width')] +
                [(s,P) for s in ('position','shade','weight','original','elements')])


class Location(c.Structure):
    _fields_ = [('epoch',Q), ('id',Q), ('page',U), ('vertex',U), ('index',U), ('fresh',U)]


class Stats(c.Structure):
    _fields_ = [(name,Q) for name in ('live','retired','used_bytes','pages','peak_bytes','uploads','hits')]


Writer = c.CFUNCTYPE(c.c_int,c.POINTER(Location))


def build(work: Path):
    work = Path(work).resolve()
    work.mkdir(parents=True,exist_ok=True)
    env = dict(os.environ,TEMP=str(SCRATCH),TMP=str(SCRATCH),TMPDIR=str(SCRATCH))
    SCRATCH.mkdir(parents=True,exist_ok=True)
    msvc = shutil.which('cl.exe') and os.name=='nt'
    binary = work/('store.dll' if os.name=='nt' else 'store.so')
    test = work/('store_test.exe' if os.name=='nt' else 'store_test')
    for output,src,lib in ((test,HERE.parent/'mesh_store_test.cpp',False),
                           (binary,HERE/'store.cpp',True)):
        if msvc:
            cmd = ['cl.exe','/nologo','/std:c++20','/O2','/EHsc','/permissive-','/W4','/WX']
            if lib:
                cmd.append('/LD')
            cmd.extend([src, '/Fe:'+str(output)])
        else:
            cmd = [os.environ.get('CXX','g++'),'-std=c++20','-O2','-Wall','-Wextra','-Werror','-pthread']
            if lib:
                cmd += ['-shared','-fPIC']
                if os.name=='nt':
                    cmd.append('-static')
            cmd += [src,'-o',output]
        subprocess.run(cmd,cwd=work,env=env,check=True)
    subprocess.run([test],cwd=work,env=env,check=True,timeout=60)
    dll = c.CDLL(str(binary))
    if (c.sizeof(Geometry),Geometry.position.offset,c.sizeof(Location),c.sizeof(Stats)) != (88,48,32,56):
        raise RuntimeError('mesh store ABI mismatch')
    for fn,ret,args in (
            (dll.store_create,P,[Q,U]),(dll.store_destroy,None,[P]),(dll.store_error,c.c_char_p,[P]),
            (dll.store_put,c.c_int,[P,c.POINTER(Geometry),Writer,c.POINTER(Location)]),
            (dll.store_touch,c.c_int,[P,c.POINTER(Location),Q]),
            (dll.store_remove,c.c_int,[P,c.POINTER(Location)]),
            (dll.store_collect,c.c_int,[P,Q]),(dll.store_stats,c.c_int,[P,c.POINTER(Stats)])):
        fn.argtypes, fn.restype = args, ret
    return dll


def unsigned(value, width=32):
    v = index(value)
    if not 0 <= v < (1<<width):
        raise ValueError(f'not a uint{width}')
    return v


class Store:
    def __init__(self,dll,pages=8):
        self.dll = dll
        self.ctx = dll.store_create(unsigned(next(EPOCHS),64),unsigned(pages))
        if not self.ctx:
            raise ValueError('invalid store or out of memory')

    def __enter__(self):
        return self

    def __exit__(self,*_):
        self.dll.store_destroy(self.ctx)
        self.ctx = None

    def _call(self,fn,*args):
        if not self.ctx:
            raise RuntimeError('closed mesh store')
        status = fn(self.ctx,*args)
        if status == 1:
            raise MemoryError('mesh page budget exhausted')
        if status:
            raise RuntimeError(self.dll.store_error(self.ctx).decode())

    def put(self,asset,lod,face,revision,positions,shading,weights,indices,*,original=None,upload=None):
        """On a miss, copy with upload(location) before publication. Raise to roll back."""
        if not isinstance(asset,bytes) or len(asset)!=16:
            raise ValueError('mesh asset must be 16 bytes')
        arrays = [np.ascontiguousarray(s) for s in (positions,shading)]
        widths = [4,12]
        if weights is not None:
            arrays.append(np.ascontiguousarray(weights))
            widths.append(4)
        if original is not None:
            if weights is None:
                raise ValueError('pre-bind coordinates require rigged weights')
            arrays.append(np.ascontiguousarray(original))
            widths.append(8)
        n = unsigned(len(arrays[0]))
        if any(a.dtype != np.float32 or a.shape != (n,w) or not a.flags.aligned
               for a,w in zip(arrays,widths)):
            raise ValueError('expected aligned float32 mesh streams')
        idx = np.ascontiguousarray(indices)
        if idx.ndim!=1 or idx.dtype not in (np.uint16,np.uint32) or not idx.flags.aligned:
            raise ValueError('expected a local uint16 or uint32 index stream')
        g = Geometry((c.c_uint8*16).from_buffer_copy(asset),unsigned(revision,64),
                     unsigned(lod),unsigned(face),n,unsigned(len(idx)),idx.itemsize,
                     arrays[0].ctypes.data,arrays[1].ctypes.data,
                     arrays[2].ctypes.data if weights is not None else None,
                     arrays[3].ctypes.data if original is not None else None,idx.ctypes.data)
        errors = []

        def write(location):
            try:
                upload(Location.from_buffer_copy(location.contents))
                return 1
            except BaseException as e:
                errors.append(e)
                return 0
        out = Location()
        try:
            self._call(self.dll.store_put,c.byref(g),Writer(write) if upload else Writer(),c.byref(out))
        except RuntimeError as err:
            if errors:
                raise errors[0] from err
            raise
        return out

    def touch(self,r,serial):
        self._call(self.dll.store_touch,c.byref(r),unsigned(serial,64))

    def remove(self,r):
        self._call(self.dll.store_remove,c.byref(r))

    def collect(self,completed):
        self._call(self.dll.store_collect,unsigned(completed,64))

    def stats(self):
        out = Stats()
        self._call(self.dll.store_stats,c.byref(out))
        return {name:getattr(out,name) for name,_ in out._fields_}


if __name__ == '__main__':
    build(SCRATCH/'mesh-store')
