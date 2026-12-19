# SPDX-License-Identifier: GPL-3.0-or-later
"""Batch shadow proxy reduction with the bundled Windows meshoptimizer."""
import ctypes as C
import functools
import operator
import os
from pathlib import Path
import subprocess

import numpy as np


SOURCE = Path(__file__).resolve()
ROOT = SOURCE.parents[3]
TMP = ROOT / '.fixture-tmp/m01'
PKG = ROOT / 'build-vc180-m1/packages'
DLL = TMP / 'proxy_reduce.dll'
UINT_MAX = 2**32-1


@functools.cache
def worker():
    cmd = SOURCE.with_suffix('.cmd')
    inputs = (cmd, SOURCE.with_suffix('.cpp'), PKG/'include/meshoptimizer/meshoptimizer.h',
              PKG/'lib/release/meshoptimizer.lib')
    if not DLL.exists() or DLL.stat().st_mtime_ns < max(p.stat().st_mtime_ns for p in inputs):
        TMP.mkdir(parents=True, exist_ok=True)
        subprocess.run([str(cmd)], cwd=TMP, env=dict(os.environ, TEMP=str(TMP), TMP=str(TMP)),
                       check=True)
    fn = C.CDLL(str(DLL)).simplify_parts
    pointer, size = C.c_void_p, C.c_size_t
    fn.argtypes = [pointer, size, pointer, size, pointer, size, size, C.c_int, pointer, pointer]
    fn.restype = C.c_int
    return fn


def simplify(vertices, indices, counts, target, mode):
    """Return original global vertex IDs in triangle triples and new part counts.

    target is a whole-mesh triangle goal, with at least one per nonempty part.
    'safe' and 'sloppy' use relative error 1.0. The former retains topology
    constraints. 'mm1' and 'mm10' use absolute error in metres. No mode
    guarantees preservation of projected shadow coverage.
    """
    modes = ('safe', 'sloppy', 'mm1', 'mm10')
    if mode not in modes:
        raise ValueError('unknown reduction mode')
    target = operator.index(target)
    if target < 0:
        raise ValueError('negative triangle budget')
    xyz = np.require(vertices, dtype=np.float32, requirements=['A', 'C'])
    tri, sizes = np.asarray(indices), np.asarray(counts)
    if (xyz.ndim != 2 or xyz.shape[1] != 3 or len(xyz) > UINT_MAX
            or not np.isfinite(xyz).all()):
        raise ValueError('expected finite Nx3 positions')
    if (tri.ndim != 2 or tri.shape[1] != 3 or tri.size > UINT_MAX
            or (tri.size and (tri.dtype.kind not in 'iu' or tri.min() < 0 or tri.max() >= len(xyz)))):
        raise ValueError('expected valid global triangle triples')
    if (sizes.ndim != 1 or sizes.size > UINT_MAX
            or (sizes.size and (sizes.dtype.kind not in 'iu' or sizes.min() < 0 or sizes.max() > len(tri)))
            or int(sizes.sum(dtype=np.uint64)) != len(tri)):
        raise ValueError('expected triangle counts partitioning the mesh')
    tri = np.require(tri, dtype=np.uint32, requirements=['A', 'C'])
    sizes = np.require(sizes, dtype=np.uint32, requirements=['A', 'C'])
    if target >= len(tri):
        return tri.copy(), sizes.copy()
    result, totals = np.empty_like(tri), np.empty_like(sizes)
    status = worker()(xyz.ctypes.data, len(xyz), tri.ctypes.data, len(tri),
                      sizes.ctypes.data, len(sizes), target, modes.index(mode),
                      result.ctypes.data, totals.ctypes.data)
    if status or np.any(totals > sizes) or np.any((sizes != 0) != (totals != 0)):
        raise RuntimeError(f'invalid meshoptimizer result ({status})')
    return result[:int(totals.sum())].copy(), totals


def checks():
    # Two parts share the global buffer with interleaved, sparse identifiers.
    n = 48
    x, y = np.meshgrid(np.arange(n), np.arange(n))
    sheet = np.column_stack((x.ravel()/n, y.ravel()/n, np.zeros(n*n)))
    xyz = np.repeat(sheet, 2, axis=0).astype(np.float32)
    xyz[1::2, 2] += 1
    start = (y[:-1, :-1]*n + x[:-1, :-1]).reshape(-1, 1)
    grid = np.vstack((start+[0, 1, n], start+[n, 1, n+1])) * 2
    tri = np.vstack((grid, grid+1, [[7, 8, 11], [1, 1, 1], [1, 1, 1]])).astype(np.uint32)
    sizes = [len(grid), 0, len(grid), 1, 2]
    for mode in ('safe', 'sloppy'):
        exact, original = simplify(xyz, tri, sizes, len(tri), mode)
        assert np.array_equal(exact, tri) and np.array_equal(original, sizes)
        for goal in (1000, 0):
            output, counts = simplify(xyz, tri, sizes, goal, mode)
            assert output.shape == (counts.sum(), 3) and len(output) < len(tri)
            assert output.dtype == counts.dtype == np.uint32
            a, b = int(counts[0]), int(counts[2])
            assert counts[1] == 0 and counts[3] == 1 and 1 <= counts[4] <= 2 and min(a, b) > 0
            assert (output[:a] % 2 == 0).all() and (output[a:a+b] % 2 == 1).all()
            assert np.array_equal(output[a+b], tri[-3]) and (output[a+b+1:] == 1).all()
            assert output.max() < len(xyz)
            print(mode, 'source', len(tri), 'goal', goal, 'parts', counts.tolist())
    assert simplify(xyz[:0], tri[:0], [], 0, 'safe')[0].shape == (0, 3)
    for bad, parts in ((tri, [1]), (tri, [-1, len(tri)+1]), ([[0, 1, len(xyz)]], [1])):
        try:
            simplify(xyz, bad, parts, 1, 'safe')
        except ValueError:
            continue
        raise AssertionError('invalid mesh accepted')


if __name__ == '__main__':
    checks()
    print('PASS')
