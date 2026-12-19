# SPDX-License-Identifier: GPL-3.0-or-later
"""Two-sided point-to-floor visibility reference over supplied opaque geometry."""
import functools
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

import numpy as np

from replay import require

SOURCE = Path(__file__).resolve().with_suffix('.cpp')
TMP = SOURCE.parents[3]/'.fixture-tmp'/'m01'


@functools.cache
def worker():
    """Keep the executable in a private temporary directory for this process."""
    compiler = shutil.which('g++')
    require(compiler, 'g++ required for point ray reference')
    TMP.mkdir(parents=True, exist_ok=True)
    scratch = tempfile.TemporaryDirectory(dir=TMP)
    binary = Path(scratch.name)/('rays.exe' if os.name == 'nt' else 'rays')
    env = dict(os.environ, TEMP=str(TMP), TMP=str(TMP), TMPDIR=str(TMP))
    command = [compiler, '-std=c++17', '-O3', '-ffp-contract=off', '-pthread',
               str(SOURCE), '-o', str(binary)]
    if os.name == 'nt':
        command.append('-static')
    subprocess.run(command, cwd=scratch.name, env=env, check=True)
    return scratch, binary, env


def blocked(triangles, lamps, receivers):
    """Return bool[L,R]. Exclude the lamp's 5 cm axial near volume and
    the last 1 mm in Z above each floor receiver. All distances in metres.
    """
    return trace(triangles, lamps, receivers)


def trace(triangles, lamps, receivers, disk=None):
    """Run the binary blocker query or integrate visibility over disk offsets."""
    area = disk is not None
    dtype = np.dtype('<f4' if area else bool)
    if area:
        disk = np.ascontiguousarray(disk, dtype='<f8')
        require(disk.ndim == 2 and disk.shape[1] == 2 and 0 < len(disk) < 2**32 and
                np.isfinite(disk).all(), 'invalid emitter samples')
    arrays = [np.ascontiguousarray(a, dtype='<f8') for a in (triangles, lamps, receivers)]
    for data, shape in zip(arrays, ((3, 3), (3,), (3,)), strict=True):
        require(data.ndim == 1+len(shape) and data.shape[1:] == shape and
                len(data) < 2**32 and np.isfinite(data).all(), 'invalid point ray geometry')
    mesh, lights, floor = arrays
    shape = (len(lights), len(floor))
    if not lights.size or not floor.size:
        return np.empty(shape, dtype=dtype)
    require(lights[:, 2].min() > floor[:, 2].max(), 'point lamps must be above the floor')
    if not mesh.size:
        return np.full(shape, area, dtype=dtype)
    scratch, binary, env = worker()
    command = [str(binary), '--area'] if area else [str(binary)]
    with subprocess.Popen(command, cwd=scratch.name, env=env,
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE) as task:
        task.stdin.write(struct.pack('<3I', len(mesh), *shape))
        for data in arrays:
            task.stdin.write(memoryview(data).cast('B'))
        if area:
            task.stdin.write(struct.pack('<I', len(disk)))
            task.stdin.write(memoryview(disk).cast('B'))
        task.stdin.close()
        result = task.stdout.read()
        require(task.wait() == 0 and len(result) == shape[0]*shape[1]*dtype.itemsize, 'ray worker failed')
    return np.frombuffer(result, dtype=dtype).reshape(shape)


def checks():
    z = 3576.
    lamps = np.array([[0., 0., z+2], [1., 0., z+2]])
    floor = np.array([[0., 0., z], [1., 0., z], [1.01, 0., z], [-1., 0., z], [0., 2., z]])

    def square(height):
        v = np.array([[-.5, -.5, z+height], [.5, -.5, z+height],
                      [.5, .5, z+height], [-.5, .5, z+height]])
        return v[[[0, 1, 2], [3, 2, 0]]]

    wall = square(1.)
    expected = [[True, True, False, True, False], [True, False, False, True, False]]
    require(np.array_equal(blocked(wall, lamps, floor), expected), 'shared edge or winding')
    extras = np.concatenate([square(h) for h in (-1., 0., .0005, .001, 1.96, 2., 4.)])
    require(not blocked(extras, lamps, floor).any(), 'endpoint exclusion')
    require(not blocked(square(1.95), lamps[:1], floor).any(), 'near plane endpoint')
    mixed = np.concatenate([wall, extras])
    require(np.array_equal(blocked(mixed[::-1, ::-1], lamps, floor), expected), 'BVH mismatch')
    require(blocked(square(.0015), lamps[:1], floor[:1])[0, 0], 'near floor blocker')
    steep = np.array([[4., 0., z]])
    require(blocked(square(1.96), lamps[:1], steep)[0, 0], 'near clip used only Z')
    require(not blocked(square(1.98), lamps[:1], steep)[0, 0], 'near clip inside cube')
    require(not blocked(wall[:0], lamps, floor).any(), 'empty mesh')


if __name__ == '__main__':
    checks()
    print('PASS')
