# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate complete faces in a separate process with the configured M1 LLVolume."""
from pathlib import Path
import struct
import subprocess
from typing import NamedTuple

import numpy as np
from oracle import compile_m1


class Face(NamedTuple):
    name: str
    positions: np.ndarray
    normals: np.ndarray
    tangents: np.ndarray
    uv: np.ndarray
    indices: np.ndarray


def load(work: Path) -> list[Face]:
    work = work.resolve()
    exe = work / 'fixtures.exe'
    compile_m1(Path(__file__).with_suffix('.cpp'), work, exe)
    subprocess.run([exe], check=True, cwd=work)
    faces = []
    with (work / 'fixtures.bin').open('rb') as stream:
        while header := stream.read(12):
            length, n, k = struct.unpack('<III', header)
            name = stream.read(length).decode('ascii')
            raw = np.fromfile(stream, '<f4', n * 12).reshape(n, 12)
            indices = np.fromfile(stream, '<u2', k)
            if (n < 3 or not k or k % 3 or len(indices) != k or indices.max() >= n
                    or not np.isfinite(raw).all() or not np.isin(raw[:, 9], [-1, 1]).all()):
                raise ValueError(f'Invalid LLVolume face {name}')
            faces.append(Face(name, np.pad(raw[:, :3], ((0, 0), (0, 1))),
                              np.pad(raw[:, 3:6], ((0, 0), (0, 1))),
                              raw[:, 6:10].copy(), raw[:, 10:].copy(), indices))
    expected = {'prim/box': 6, 'prim/twisted-tube': 4, 'sculpt/saddle': 1,
                'sculpt/mirrored': 1, 'mesh/fan': 4}
    if [f.name for f in faces] != [f'{kind}/{i}' for kind, n in expected.items() for i in range(n)]:
        raise ValueError('Missing or unexpected LLVolume faces')
    fans = [f for f in faces if f.name.startswith('mesh/')]
    if [len(f.positions) for f in fans] != [3, 4, 5, 6] or not (fans[2].tangents[:, 3] == -1).all():
        raise ValueError('Lost vertex padding or mirrored UV coverage')
    return faces
