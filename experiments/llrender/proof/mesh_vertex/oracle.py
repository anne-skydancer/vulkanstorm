# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile and run the pinned viewer's actual full-rebuild face writer."""
import ctypes as ct
from hashlib import sha256
import os
from pathlib import Path
import re
import subprocess
from xml.etree import ElementTree

import numpy as np

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
BUILD = ROOT/'build-vc180-m1'
WORK = ROOT/'.fixture-tmp/m01/vertex-oracle'
PIN = '1bb36b08dc4cbf3573f9af4047f8c1c817b68981'
FIRESTORM = '4ac201fdc56127de27de34567286885f4e75d194'
METHOD_DIGEST = {
    PIN: '0acd7100438a1fba23d13f41e3746946fd4e5452402cd627d36d886211cb9c73',
    FIRESTORM: '03911fc1f821b5b60d17a3bd0683f279cbdf16382a577f36920b23830af0313f',
}

RIGGED, PLANAR, ANIMATED, MATERIAL, PBR, ALPHA, SPECULAR = (1 << i for i in range(7))
UV = np.dtype([('scale','f4',2), ('offset','f4',2), ('rotation','f4')])
FACE = np.dtype([(s,'f4',16) for s in ('position','normal','animation')] +
                [(s,'f4',3) for s in ('scale','sun','moon')] +
                [('color','f4',4), ('glow','f4'), ('transform',UV,3)] +
                [(s,'u4') for s in ('flags','shiny','bump','width','height','discard','textureIndex')])
VERTEX = np.dtype([(s,'f4',4) for s in ('position','normal','tangent','weights')] +
                  [('uv','f4',(3,2)), ('color','u4'), ('glow','u4')])
PREPARED = np.dtype([('normal','f4',16)] +
                    [(s,'f4',3) for s in ('cosine','sine','rayS','rayT')] +
                    [('color','u4'), ('glow','u4')])
if (FACE.itemsize, VERTEX.itemsize, PREPARED.itemsize) != (336, 96, 120):
    raise RuntimeError('unexpected mesh oracle ABI')


def _methods(source):
    methods = []
    for signature in ('void planarProjection(', 'static void xform(', 'static void xform4a(',
                      'bool LLFace::getGeometryVolume('):
        begin = source.index('\n'+signature) + 1
        end = source.index('\n}\n', begin) + 3
        methods.append(source[begin:end])
    return '\n'.join(methods)


def extract(revision, *, notice=False):
    """Hash just the four pinned methods. Preserve the licence in local build artifacts."""
    source = subprocess.check_output(['git','show',revision+':indra/newview/llface.cpp'],
                                     cwd=ROOT, text=True, encoding='utf-8-sig')
    extracted = _methods(source)
    if sha256(extracted.encode()).hexdigest() != METHOD_DIGEST[revision]:
        raise RuntimeError(f'unexpected face writer or extraction boundary at {revision}')
    if revision == PIN and _methods((ROOT/'indra/newview/llface.cpp').read_text(encoding='utf-8-sig')) != extracted:
        raise RuntimeError('working tree face writer changed since the pinned comparison')
    if notice:
        return source[:source.index('*/')+2]+'\n'+extracted
    return extracted


def build(fast: bool = False, *, firestorm: bool = False) -> Path:
    """Run under vcvars64 with the M1 build configured. Extracted code stays local."""
    mode = 'fast' if fast else 'precise'
    work = WORK/('firestorm' if firestorm else 'viewer')/mode
    work.mkdir(parents=True, exist_ok=True)
    revision = FIRESTORM if firestorm else PIN
    (work/'face.inc').write_text(extract(revision, notice=True), encoding='utf-8', newline='\n')
    output = work/f'oracle_{work.parent.name}_{mode}.dll'
    compile_m1(HERE/'oracle.cpp', work, output, fast)
    return output


def compile_m1(source: Path, work: Path, output: Path, fast: bool = False):
    """Use the viewer's own configured headers and linked runtime for both fixture tools."""
    source, work, output = source.resolve(), work.resolve(), output.resolve()
    work.mkdir(parents=True, exist_ok=True)
    mode = 'fast' if fast else 'precise'
    project = ElementTree.parse(BUILD/'newview/vulkanstorm-bin.vcxproj')
    config, = [e for e in project.findall('{*}ItemDefinitionGroup') if 'RelWithDebInfo' in e.get('Condition','')]
    cpp = config.find('{*}ClCompile')
    if (cpp.findtext('{*}FloatingPointModel') != 'Precise' or
            cpp.findtext('{*}EnableEnhancedInstructionSet') != 'AdvancedVectorExtensions2'):
        raise RuntimeError('M1 viewer configuration no longer matches precise/AVX2')
    flags = ['/nologo','/std:c++20','/MD','/O2','/fp:'+mode,'/EHsc','/bigobj','/permissive-',
             '/arch:AVX2','/Gy','/Gw','/W3','/external:W0','/DWIN32_LEAN_AND_MEAN=',
             '/I'+str(ROOT/'indra/newview'),'/I'+str(work)]
    for attr,prefix in [('PreprocessorDefinitions','/D'),('AdditionalIncludeDirectories','/I')]:
        flags.extend(prefix+s for s in cpp.findtext('{*}'+attr).split(';')
                     if s and not s.startswith(('%','CMAKE_','WIN32_LEAN_AND_MEAN')))
    flags.extend('/external:I'+s for s in re.findall(r'/external:I "([^"]+)"',cpp.findtext('{*}AdditionalOptions')))
    libs = [BUILD/n/'RelWithDebInfo'/(n+'.lib') for n in ('llcharacter','llmath','llcommon','llmeshoptimizer')]
    other = ['meshoptimizer','apr-1','aprutil-1','libexpat','zlib','libboost_fiber','libboost_context',
             'libboost_thread','libboost_filesystem','libboost_program_options','libboost_url']
    libs.extend(BUILD/'packages/lib/release'/(n+'.lib') for n in other)
    win = 'kernel32 user32 shell32 advapi32 ws2_32 mswsock psapi winmm netapi32 ole32 dbghelp rpcrt4 bcrypt'
    if output.suffix.lower() == '.dll':
        flags.append('/LD')
    subprocess.run(['cl',*flags,source,'/link','/OUT:'+str(output),'/OPT:REF',
                    *libs, *(n+'.lib' for n in win.split())],check=True,cwd=work,
                   env=dict(os.environ,TEMP=str(work),TMP=str(work)))


def matrices(dll, view: np.ndarray, projection: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Return projection @ view and inverse(view).T[:3,:3] in natural array indexing."""
    # GLM's column-major ABI changes storage order only, never matrix indexing.
    view, projection = (np.asfortranarray(m, dtype=np.float32) for m in (view, projection))
    if view.shape != (4,4) or projection.shape != (4,4):
        raise ValueError('expected two 4x4 matrices')
    mvp = np.empty((4,4), dtype=np.float32, order='F')
    normal = np.empty((3,3), dtype=np.float32, order='F')
    function = dll.sync_matrices
    function.argtypes = [ct.c_void_p]*4
    function.restype = ct.c_int
    if (function(view.ctypes.data, projection.ctypes.data, mvp.ctypes.data, normal.ctypes.data) or
            not np.isfinite(mvp).all() or not np.isfinite(normal).all()):
        raise ValueError('non-finite or singular view transform')
    return mvp.copy(), normal.copy()


def bind(dll, face, vertices):
    """Independently apply a rig's bind shape matrix to the decoded source attributes."""
    face = np.asarray(face, dtype=FACE).reshape(())
    out = np.array(vertices, dtype=VERTEX, order='C', copy=True).reshape(-1)
    if not (int(face['flags']) & RIGGED and 0 < len(out) <= 65535):
        raise ValueError('bind requires a rigged face')
    function = dll.bind_shape
    function.argtypes = [ct.c_void_p, ct.c_void_p, ct.c_uint32]
    function.restype = ct.c_int
    if function(face.ctypes.data, out.ctypes.data, len(out)):
        raise RuntimeError('invalid bind shape')
    return out


def bump(dll, face, vertices):
    """Compatibility path for legacy UV1. Input attributes are still in object space."""
    face = np.asarray(face, dtype=FACE).reshape(())
    vertices = np.ascontiguousarray(vertices, dtype=VERTEX).reshape(-1)
    if not (0 < len(vertices) <= 65535):
        raise ValueError('invalid bump face')
    out = np.empty((len(vertices), 2), dtype=np.float32)
    function = dll.bump_uv
    function.argtypes = [ct.c_void_p, ct.c_void_p, ct.c_uint32, ct.c_void_p]
    function.restype = ct.c_int
    if function(face.ctypes.data, vertices.ctypes.data, len(vertices), out.ctypes.data):
        raise ValueError('bump requires a non-material legacy bump face')
    return out


def evaluate(dll, face, vertices, indices, base=0):
    face = np.asarray(face, dtype=FACE).reshape(())
    vertices = np.ascontiguousarray(vertices, dtype=VERTEX).reshape(-1)
    indices = np.asarray(indices).reshape(-1)
    if not (0 < len(vertices) <= 65535 and 0 < len(indices) <= 0x7fffffff and
            indices.dtype.kind in 'iu' and 0 <= indices.min() and indices.max() < len(vertices)
            and 0 <= base <= 65535 - int(indices.max())):
        raise ValueError('invalid face range or rebased index')
    indices = np.ascontiguousarray(indices, dtype=np.uint16)
    out = np.zeros_like(vertices)
    rebased = np.empty_like(indices)
    prepared = np.zeros(1, dtype=PREPARED)
    oracle = dll.oracle
    p = ct.c_void_p
    oracle.argtypes = [p, p, ct.c_uint32, p, ct.c_uint32, ct.c_uint16, p, p, p]
    oracle.restype = ct.c_int
    rc = oracle(face.ctypes.data, vertices.ctypes.data, len(vertices), indices.ctypes.data, len(indices),
                base, out.ctypes.data, rebased.ctypes.data, prepared.ctypes.data)
    if rc:
        raise RuntimeError(f'LLFace reference failed with status {rc}')
    return out, rebased, prepared[0]
