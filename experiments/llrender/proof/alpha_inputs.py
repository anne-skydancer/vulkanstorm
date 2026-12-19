# SPDX-License-Identifier: GPL-3.0-or-later
"""Private M1SP/M1GM wearer inputs for offline transparency comparisons.

All six samples include the classic body and every non-HUD linked part,
including zero-base-alpha parts. Exclude these from any claimed savings.
The packets describe geometry, not visibility, draw calls or screen coverage.
"""
import argparse
import json
from pathlib import Path

import schedule_triangles as source
import numpy as np

from coverage_person import anchor, body_record
from replay import decode, require
from room import skin


# first and count address the flat global index array, in indices, not bytes.
# kind: body / rigid / rigged. family: body or unknown / TE / legacy material / glTF.
# alpha: opaque / blend / mask / unresolved. flags: fullbright, two-sided,
# emissive alpha. The independent flags survive any tint-forced blend.
PART = np.dtype([
    ('first', '<u4'), ('count', '<u4'), ('layer', '<u4'), ('family', '<u4'),
    ('alpha', '<u4'), ('flags', '<u4'), ('kind', '<u4'), ('captured', '<u4'),
    ('base', '<f4', 4), ('emissive', '<f4', 3), ('cutoff', '<f4'),
    ('glow', '<f4'), ('metallic', '<f4'), ('roughness', '<f4'), ('gloss', '<f4'),
    ('uv_transform', '<f4', 5), ('recorded_alpha', '<u4'),
])


def _transform(raw, material):
    """Mirror room.slang transformUV. Leave coordinates unwrapped for derivatives."""
    transform = np.asarray(material.uv, dtype='f4')
    scale, offset, angle = transform[:2], transform[2:4], transform[4]
    c, s = np.cos(angle), np.sin(angle)
    if material.pbr:
        p = raw.copy()
        p[:, 1] = 1 - p[:, 1]
        p *= scale
    else:
        p = raw - .5
    q = p @ np.array([[c, -s], [s, c]], dtype='f4')
    if material.pbr:
        q += offset
        q[:, 1] = 1 - q[:, 1]
        return q
    return q * scale + .5 + offset


def _proxy(alpha):
    """Neutral white for solids. Periodic strands with soft edges for missing alpha."""
    image = np.full((64, 64, 4), 255, dtype='u1')
    if alpha in (1, 2):
        y, x = np.indices((64, 64)) * (2 * np.pi / 64)
        coverage = .5 + .8 * np.cos(6*x + np.sin(2*y))
        image[:, :, 3] = np.rint(255 * np.clip(coverage, 0, 1))
    return image


def _pose(room, tick, key, box, reference):
    path = room / 'packets' / f'{tick}.m1'
    census = path.read_bytes()
    details = {}
    decode(census, details=details)
    root = anchor(body_record(path.with_suffix('.m1g'), tick, key, census), key)
    front, left, up = root[:3, :3].T
    basis = np.stack([-left, up, front], axis=1)
    center = .5 * (np.asarray(box[:3]) + box[3:])

    parts = []
    xyz, triangles, nonzero, coverage, digest = source.geometry(
        room, tick, key, box, on_part=lambda p, i, kind: parts.append((p, i, kind)))
    require(tick == reference['tick'] and digest == reference['geometry_sha256']
            and coverage['complete_linked_geometry'] and coverage == reference['coverage'],
            'incomplete or changed wearer capture')
    rows = np.empty(len(parts), dtype=PART)
    normals = np.empty(xyz.shape, dtype='f4')
    raw_uv = np.empty((len(xyz), 2), dtype='f4')
    uv = np.empty_like(raw_uv)
    layers, images = {}, []
    first = 0
    for i, (part, start, kind) in enumerate(parts):
        section = slice(start, start + len(part.vertices))
        m = part.material
        raw_uv[section] = part.vertices['uv']
        uv[section] = _transform(raw_uv[section], m)
        normals[section] = skin(part, normals=True)[1] @ basis
        # Classic body geometry has no archived baked material. Preserve
        # room.unpack's solid placeholder, and mark it as uncaptured.
        family, recorded, glow = 0, m.alpha, 0.
        if kind != 'body':
            face = details[part.key[0]][2][part.face]
            family, recorded, glow = face[5], face[6], face[9]
        alpha = 0 if family == 2 and m.flags & 4 and m.alpha == 3 else m.alpha
        captured = m.pixels is not None
        token = (captured, m.texture if captured else alpha)
        if token not in layers:
            layers[token] = len(images)
            images.append(m.pixels if captured else _proxy(alpha))
        count = len(part.indices)
        # No legacy gloss or specular map was recorded. Never infer one
        # from a diffuse alpha channel, or from the glTF roughness factor.
        rows[i] = (first, count, layers[token], family, alpha, m.flags,
                   ('body', 'rigid', 'rigged').index(kind), captured, m.base, m.emissive,
                   m.cutoff, glow, m.metallic, m.roughness, -1., m.uv, recorded)
        first += count
    require(first == triangles.size and len(xyz) == coverage['vertices']
            and np.array_equal(np.repeat(rows['base'][:, 3] != 0, rows['count'] // 3), nonzero),
            'lost part or mismatched triangle order')
    require(np.isfinite(normals).all() and np.isfinite(uv).all(), 'invalid normal or UV')
    return dict(tick=tick, geometry_sha256=digest, xyz=((xyz-center) @ basis).astype('f4'),
                normal=normals, uv=uv, raw_uv=raw_uv, indices=triangles.ravel().astype('u4'),
                parts=rows, textures=np.stack(images))


def poses(room: Path):
    """Yield ticks 12–17 in metres about the wearer bounds, +X right, +Y up, +Z front.

    xyz and normal are float32[V,3], uv and raw_uv float32[V,2], indices
    uint32[I], parts a PART array, textures uint8[L,64,64,4]. The change
    of basis reflects winding. Original indices and archived zero normals
    are preserved. uv includes the recorded base transform. Only captured=1
    denotes a recorded swatch, itself a reduced image. Neither geometry nor
    pixels belong in reports.
    """
    samples = json.loads(source.TARGET.read_bytes())['samples']
    require([s['tick'] for s in samples] == list(range(12, 18)), 'wrong wearer cohort')
    for (tick, key, box, _), reference in zip(source.assignments(room), samples, strict=True):
        yield _pose(room, tick, key, box, reference)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('room', type=Path)
    for pose in poses(parser.parse_args().room):
        parts = pose['parts']
        blend = parts[(parts['alpha'] == 1) & (parts['base'][:, 3] != 0)]
        missing = blend[blend['captured'] == 0]
        print('tick', pose['tick'], 'triangles', len(pose['indices']) // 3,
              'nonzero blend', int(blend['count'].sum()) // 3,
              'of which missing swatch', int(missing['count'].sum()) // 3, flush=True)
