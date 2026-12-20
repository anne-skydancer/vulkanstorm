# SPDX-License-Identifier: GPL-3.0-or-later
"""Reproduce the 2,000-face November sample without exporting asset names."""
import argparse
from hashlib import file_digest
import json
import os
from pathlib import Path
import struct
import subprocess
from typing import NamedTuple

import numpy as np

from oracle import ROOT, compile_m1


WORK = ROOT/'.fixture-tmp/m01/real-faces'
CORPUS = ROOT/'.fixture-tmp/mesh-decode-corpus'
# Pins the sampled identities, vertex order and original decoded bytes together.
SAMPLE_SHA256 = 'f38506d4168bd3e2f081b9df9d799e24c075804dceea342b1687f8649c186719'


class Face(NamedTuple):
    name: str
    positions: np.ndarray
    normals: np.ndarray
    tangents: np.ndarray
    uv: np.ndarray
    indices: np.ndarray
    asset: int
    lod: int
    face: int
    revision: int
    weights: np.ndarray | None


def finite_tangents(face):
    """Optional shared-input exception for undefined tangent directions only.

    The raw snapshot stays intact. Cross the least-aligned axis with the
    decoded normal so even axis-aligned normals yield a nonzero tangent.
    """
    bad = ~np.isfinite(face.tangents[:,:3]).all(axis=1)
    if not bad.any():
        return face
    n = face.normals[bad,:3]
    axis = np.eye(3,dtype='f4')[np.argmin(np.abs(n),axis=1)]
    direction = np.cross(axis,n)
    length = np.linalg.norm(direction,axis=1,keepdims=True)
    if not np.all(length > 0):
        raise ValueError(f'Cannot reconstruct tangent at {face.name}')
    fixed = face.tangents.copy()
    fixed[bad,:3] = direction/length
    return face._replace(tangents=fixed)


def _read(path):
    faces = []
    seen = set()
    counts = [0]*4
    joint_max = -1
    tangent_faces = tangent_vertices = tangent_points = clamped = 0
    with path.open('rb') as src:
        seed,n,assets,slots,physics,empty,weighted,sparse,*blocks = struct.unpack('<13I',src.read(52))
        if (seed,n,assets,slots,sum(blocks)) != (20261120,2000,10500,125024,36694):
            raise ValueError('Wrong sample or November inventory')
        for i in range(n):
            a,lod,face,rigged,nv,ni = struct.unpack('<6I',src.read(24))
            key = (a,lod,face,1)  # one immutable revision in this snapshot
            name = f'november/{i}'
            if (not 0 < a <= assets or lod > 3 or key in seen or rigged > 1 or
                    not 0 < nv <= 65535 or not 0 < ni <= 33554432 or ni % 3):
                raise ValueError(f'Bad key or dimensions at {name}')
            seen.add(key)
            counts[lod] += 1
            width = 16 if rigged else 12
            v = np.fromfile(src,'<f4',nv*width).reshape(nv,width)
            idx = np.fromfile(src,'<u2',ni)
            if (len(idx) != ni or idx.max() >= nv or not np.isfinite(v[:,:6]).all() or
                    not np.isfinite(v[:,9:]).all() or
                    not np.isin(v[:,9],[-1,1]).all()):
                raise ValueError(f'Invalid indices or attributes at {name}')
            bad = ~np.isfinite(v[:,6:9]).all(axis=1)
            tangent_faces += int(bad.any())
            tangent_vertices += int(bad.sum())
            tangent_points += int(bad[idx].sum())
            w = v[:,12:].copy() if rigged else None
            if rigged:
                # Preserve the viewer's original packed joint + fraction.
                # Reject an undefined normalization instead of fabricating weights.
                if (w < 0).any() or np.any((w - np.floor(w)).sum(axis=1) <= 0):
                    raise ValueError(f'Invalid packed influence at {name}')
                joint_max = max(joint_max,int(w.max()))
                clamped += int((w>=110).sum())
            faces.append(Face(name,np.pad(v[:,:3],((0,0),(0,1))),np.pad(v[:,3:6],((0,0),(0,1))),
                              v[:,6:10].copy(),v[:,10:12].copy(),idx,*key,w))
        if src.read(1):
            raise ValueError('Trailing bytes after sample')
    return faces, {
        'seed':seed, 'assets':assets, 'blocks_by_lod':blocks[:4], 'physics_blocks':blocks[4],
        'sparse_blocks':sparse, 'total_slots':slots, 'physics_slots':physics,
        'render_no_geometry':empty, 'population':slots-physics-empty,
        'weighted_population':weighted, 'sample_by_lod':counts, 'sample_faces':n,
        'sample_assets':len({f.asset for f in faces}),
        'sample_weighted':sum(f.weights is not None for f in faces),
        'sample_max_joint_index':joint_max, 'sample_max_vertices':max(len(f.positions) for f in faces),
        'sample_vertices':sum(len(f.positions) for f in faces),
        'sample_indices':sum(len(f.indices) for f in faces),
        'sample_below_256':sum(len(f.positions) < 256 for f in faces),
        'sample_clamped_joint_lanes':clamped,
        'sample_subtriangle_faces':sum(len(f.positions) < 3 for f in faces),
        'sample_nonfinite_tangent_faces':tangent_faces,
        'sample_nonfinite_tangent_vertices':tangent_vertices,
        'sample_nonfinite_tangent_indices':tangent_points,
    }


def load(work=WORK, *, refresh=False):
    """Use a verified local sample, or build it under vcvars64 from the private snapshot."""
    work = Path(work).resolve()
    if not work.is_relative_to((ROOT/'.fixture-tmp/m01').resolve()):
        raise ValueError('The private mesh sample must stay in fixture scratch')
    work.mkdir(parents=True,exist_ok=True)
    sample = work/'sample.bin'
    if refresh or not sample.exists():
        exe = work/'real_faces.exe'
        compile_m1(Path(__file__).with_suffix('.cpp'),work,exe)
        subprocess.run([exe,CORPUS.resolve(strict=True)],cwd=work,check=True,
                       env=dict(os.environ,TEMP=str(work),TMP=str(work)))
        path = work/'sample.tmp'
    else:
        path = sample
    with path.open('rb') as src:
        checksum = file_digest(src,'sha256').hexdigest()
    if checksum != SAMPLE_SHA256:
        raise ValueError(f'Unexpected November sample bytes ({checksum}), verify the corpus and decoder')
    faces, summary = _read(path)
    summary['sample_sha256'] = checksum
    if path != sample:
        path.replace(sample)
    return faces, summary


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--refresh',action='store_true',help='rebuild from the complete corpus')
    print(json.dumps(load(refresh=parser.parse_args().refresh)[1],indent=2))
