# SPDX-License-Identifier: GPL-3.0-or-later
"""Analytic scene. Independent basis vectors and ray/plane tests, no viewer data."""
import csv
import math
import statistics
import struct
from collections import Counter
from pathlib import Path


# columns = unit forward, right, up for each face
X, Y, Z = (1, 0, 0), (0, 1, 0), (0, 0, 1)
L, D, B = (-1, 0, 0), (0, -1, 0), (0, 0, -1)
BASIS = [(X, B, D), (L, Z, D), (Y, X, Z), (D, X, B), (Z, X, D), (B, L, D)]
SIDE = 64
REV = (19, 7, 45)
LAYERS = [(11 * i + 13) % 30 for i in range(30)]


def check(ok, *info):
    if not ok:
        raise AssertionError(info)


def world(face, u, v, scale=1):
    return tuple((a + u*b + v*c)*scale for a, b, c in zip(*BASIS[face]))


def distance(face):
    return 2 + face/2


def plane(ray):
    def dot(axis):
        return sum(a*b for a, b in zip(axis, ray))
    # Nearest intersection with a unit cube, ordered planes decide ties.
    face = max(range(6), key=lambda k: dot(BASIS[k][0]))
    forward, right, up = BASIS[face]
    d = dot(forward)
    return face, dot(right)/d, dot(up)/d, d


def hole(u, v):
    return -0.5 < u < 0 and -0.25 < v < 0.25


def write(name, fmt, records):
    Path(name+'.bin').write_bytes(b''.join(struct.pack('<'+fmt, *r) for r in records))


def read(name, fmt, count):
    data = Path(name+'.bin').read_bytes()
    check(len(data) == count*struct.calcsize('<'+fmt), 'byte count', name)
    return list(struct.iter_unpack('<'+fmt, data))


def fixture():
    # Two individually indexed half-walls per face. Asymmetric hole crosses page edges.
    mesh = []
    for face in range(6):
        for x in (-1, 0):
            for u, v in [(x, -1), (x+1, -1), (x+1, 1), (x, 1)]:
                mesh.append((*world(face, u, v, distance(face)), 1.))
    write('vertices', '4f', mesh)
    write('layers', 'I', [(i,) for i in LAYERS])
    table = [(i, *REV) for i in LAYERS]
    # Poison the layer as well as a single validation field. An invalid read
    # will either be out of range or fetch an unrelated face.
    for index, field in [(0, 0), (5, 1), (10, 2), (15, 3), (16, 1), (28, 2), (21, 3), (29, 1)]:
        row = list(table[index])
        row[0] = 0xffffffff if field == 0 else LAYERS[(index+9) % 30]
        if field:
            row[field] -= 1
        table[index] = tuple(row)
    write('pages', '4I', table)
    coords = [-128, -127, -126, -113, -97, -65, -64, -63, -32, -31, -17, -2, -1, 0,
              1, 2, 15, 31, 32, 33, 63, 64, 87, 125, 126, 127, 128]
    rays = [(*world(face, u/128, v/128, s), 1., *REV, 0)
            for face in range(6) for u in coords for v in coords for s in (1, 2.75, 4.25, 7)]
    rays += [(s, 0., 0., 1., *REV, 0) for s in (0., 0.01, 2., 2.0005, 2.01, 16., 40.)]
    rays += [(7., 2., 3., 1., 18, 7, 45, 0), (7., 2., 3., 1., 19, 6, 45, 0),
             (7., 2., 3., 1., 19, 7, 44, 0)]
    write('queries', '4f4I', rays)
    return mesh, table, read('queries', '4f4I', len(rays))


def reference(q, table, stats):
    p, expected = q[:3], q[4:7]
    r = math.hypot(*p)
    if r <= 0.05 or r >= 16:
        return (6, 0, 0, 0)
    face, x, y, _ = plane(p)
    blocked = coarse = absent = 0
    for du in (-1, 0, 1):
        for dv in (-1, 0, 1):
            ray = world(face, x + du/SIDE, y + dv/SIDE)
            other, u, v, forward = plane(ray)
            stats['seam_taps'] += int(other != face)
            # Map half-open texel cells and close the final cell at +1.
            col = min(127, int((u + 1)*SIDE))
            row = min(127, int((v + 1)*SIDE))
            size = 2*SIDE
            page = 4*other + int(col >= SIDE) + 2*int(row >= SIDE)
            def valid(entry):
                return entry[1:] == expected and entry[0] < len(table)
            if not valid(table[page]):
                if not valid(table[24+other]):
                    absent += 1
                    continue
                coarse += 1
                col, row, size = col//2, row//2, SIDE
            passes_mask = hole((2*col+1)/size-1, (2*row+1)/size-1)
            blocked += int(not passes_mask and r*forward/math.hypot(*ray) > distance(other)+0.001)
    stats['parent_taps'] += coarse
    stats['unshadowed_missing_taps'] += absent
    stats['occluded_taps'] += blocked
    stats['fractional_pcf'] += int(0 < blocked < 9)
    return (face, blocked, coarse, absent)


def verify(inputs):
    check(Path('depth-only.bin').read_bytes() == Path('depth.bin').read_bytes(),
          'pruned plan differs from full readback')
    for name in ('commands.bin','depth.bin','hits.bin'):
        check(Path(name).read_bytes() == Path('single-'+name).read_bytes(), 'draw path mismatch',name)
    mesh, table, rays = inputs
    cmds = read('commands', 'IIIiI', 360)
    accepted = 0
    for idx, cmd in enumerate(cmds):
        page, quad = divmod(idx, 12)
        check(cmd == (6, cmd[1], 0, 4*quad, page) and cmd[1] in (0,1), 'ABI', idx, cmd)
        accepted += cmd[1]
        if quad//2 == (page//4 if page < 24 else page-24):
            check(cmd[1], 'visible wall rejected', page, quad)
    check(0 < accepted < len(cmds), 'no culling')
    depths = read('depth', 'f', 30 * SIDE**2)
    max_error = 0.
    for page, layer in enumerate(LAYERS):
        face, tile = divmod(page, 4) if page < 24 else (page-24, 0)
        size = 128 if page < 24 else SIDE
        z = (1/distance(face)-1/16)/(1/0.05-1/16)
        for i in range(SIDE**2):
            row, col = divmod(i, SIDE)
            u = (2*(col + (tile%2)*SIDE)+1)/size - 1
            v = (2*(row + (tile//2)*SIDE)+1)/size - 1
            target = 0 if hole(u, v) else z
            actual, = depths[layer*SIDE**2+i]
            err = abs(actual-target)
            check(err < 1e-7, 'depth', page, col, row, actual, target)
            max_error = max(max_error, err)
    stats = Counter()
    failures = []
    for idx, (q, actual) in enumerate(zip(rays, read('hits', '4I', len(rays)))):
        expected = reference(q, table, stats)
        if expected != actual:
            failures.append((idx, q, actual, expected))
    check(not failures, 'visibility', len(failures), failures[:5])
    check(min(stats.values()) > 0 and len(stats) == 5, 'coverage', stats)
    with open('times.csv', newline='') as stream:
        samples = list(csv.DictReader(stream))
    check(len(samples) == 192, 'sample count')
    timing = {'multi':{},'single':{},'paired_saving_us':{}}
    for key in list(samples[0])[2:]:
        values = {}
        for mode in ('multi','single'):
            group = [s for s in samples if s['mode']==mode]
            check([int(s['pair']) for s in group]==list(range(96)), 'pairs')
            values[mode] = [float(s[key]) for s in group]
            seq = sorted(values[mode])
            check(all(math.isfinite(t) and t>=0 for t in seq), 'timer', key)
            timing[mode][key] = dict(median=round(statistics.median(seq),4),
                                     p95=seq[math.ceil(0.95*len(seq))-1], maximum=seq[-1])
        diff = [s-m for s,m in zip(values['single'],values['multi'])]
        timing['paired_saving_us'][key]=dict(median=round(statistics.median(diff),4),
                                             positive=sum(t>0 for t in diff))
    return dict(pages=len(table), depth_texels=len(depths), worst_abs_depth_error=max_error,
                commands=len(cmds), accepted=accepted, queries=len(rays), mismatches=0,
                coverage=dict(stats), warmups_per_mode=12, pairs=len(samples)//2,
                byte_identical_draw_paths=True, byte_identical_depth_only=True, timing=timing)
