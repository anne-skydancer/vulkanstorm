# SPDX-License-Identifier: GPL-3.0-or-later
"""Stress the point probe at a fixed receiver under a synthetic camera orbit."""
from collections import Counter
import csv
import math
import statistics
import struct

from vectors import BASIS, LAYERS, REV, SIDE, check, plane, read, reference, world, write


PITCHES = (10, 30, 50, 70, 70, 50, 30, 10)
YAWS = range(0, 360, 15)
# Texel coordinates relative to the centre of a 128-square face. With v=4
# the straight left edge of the analytic opening is exactly at u=-32.
CONTROLS = (("wall", 21.5, 9), ("opening", -15.5, 0), ("partial", -32.5, 6))


def f32(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


def dot(left, right):
    return sum(a*b for a, b in zip(left, right))


def round_trip(point, face, yaw, pitch):
    """Project a known point, store binary32 NDC and reversed depth, reconstruct.

    Work in a light-relative frame. This tests view reconstruction independently
    of the scene's camera rasterization, coverage, specular term and motion.
    """
    normal, a, b = BASIS[face]
    y, p = map(math.radians, (yaw, pitch))
    tangent = [math.cos(y)*i + math.sin(y)*j for i, j in zip(a, b)]
    right = [math.cos(y)*j - math.sin(y)*i for i, j in zip(a, b)]
    up = [math.cos(p)*n - math.sin(p)*t for n, t in zip(normal, tangent)]
    forward = [math.sin(p)*n + math.cos(p)*t for n, t in zip(normal, tangent)]
    axes = right, up, forward
    eye = [7*n - 14*f for n, f in zip(normal, forward)]
    offset = [v-e for v, e in zip(point, eye)]
    x, y, d = (dot(axis, offset) for axis in axes)
    near, far = 0.05, 128.0
    sy = math.tan(math.pi/6)
    sx = sy*16/9
    check(near < d < far and abs(x) < sx*d and abs(y) < sy*d, "point outside camera")
    u, v = f32(x/(sx*d)), f32(y/(sy*d))
    z = f32(near*(far-d)/(d*(far-near)))
    depth = f32(near*far/(near+z*(far-near)))
    view = f32(u*sx*depth), f32(v*sy*depth), depth
    return tuple(f32(e+dot(col, view)) for e, col in zip(eye, zip(*axes)))


def prepare():
    # Keep every fine page valid. An allocation, parent or stale owner cannot
    # explain a change in this control. Use the same walls and layer permutation.
    write("pages", "4I", [(layer, *REV) for layer in LAYERS])
    queries = []
    probes = []
    max_error = 0.0

    for face in range(6):
        for yaw in YAWS:
            for pitch in PITCHES:
                for label, x, expected in (*CONTROLS, ("edge", -32, None)):
                    point = world(face, x/SIDE, 4/SIDE, 7)
                    reconstructed = round_trip(point, face, yaw, pitch)
                    sample_face, u, v, _ = plane(reconstructed)
                    check(sample_face == face, "unexpected face change")
                    max_error = max(max_error, abs(u*SIDE-x), abs(v*SIDE-4))
                    probes.append((face, yaw, pitch, label, expected))
                    queries.append((*reconstructed, 1., *REV, 0))
    check(max_error < 0.001, "unstable reconstruction", max_error)
    # Sweep through two corners of the opening in eighth-texel steps.
    # The second corner crosses a page boundary. Test cube edges too.
    for face in range(6):
        for x, y, extent in [(-32, -16, 16), (0, 16, 16), (63, 63, 7)]:
            for i in range(-extent, extent+1):
                for j in range(-extent, extent+1):
                    queries.append((*world(face, (x+i/8)/SIDE, (y+j/8)/SIDE, 7), 1., *REV, 0))
    queries.append((*world(0, 0, 0, 7), 1., REV[0]-1, *REV[1:], 0))
    write("queries", "4f4I", queries)
    return probes, max_error, read("queries", "4f4I", len(queries))


def outputs(count):
    hits = read("hits", "4I", count)
    check(read("single-hits", "4I", count) == hits, "orbit draw path mismatch")
    return hits


def analytic(point):
    # All test rays are behind the walls. The exact continuous visible
    # fraction is the area where a 3x3 footprint overlaps the rectangular hole.
    face, u, v, _ = plane(point)
    width = max(0, min(0, u*SIDE+1.5) - max(-32, u*SIDE-1.5))
    height = max(0, min(16, v*SIDE+1.5) - max(-16, v*SIDE-1.5))
    return face, width*height/9


def timing():
    with open("times.csv", newline="") as stream:
        samples = sorted(float(row["resolve_us"]) for row in csv.DictReader(stream)
                         if row["mode"] == "multi")
    check(len(samples) == 96 and all(t >= 0 and math.isfinite(t) for t in samples), "timer")
    return dict(samples=len(samples), median_us=statistics.median(samples),
                p95_us=samples[math.ceil(0.95*len(samples))-1], maximum_us=samples[-1])


def verify(inputs, weighted):
    probes, max_error, queries = inputs
    hits = outputs(len(queries))
    errors, edge, repeated = [], [], {}
    if weighted:
        check(hits[-1][2:] == (0, 16), "stale owner was sampled")
        for q, (face, bits, loads, invalid) in zip(queries[:-1], hits[:-1], strict=True):
            expected_face, expected = analytic(q[:3])
            value = struct.unpack("<f", struct.pack("<I", bits))[0]
            check(face == expected_face and invalid == 0 and loads in (9, 12, 16), "bad filter support")
            check(0 <= value <= 1, "invalid visibility")
            errors.append(abs(value-expected))
        check(max(errors) < 0.00001, "continuous coverage mismatch", max(errors))
    else:
        table = [(layer, *REV) for layer in LAYERS]
        stats = Counter()
        for q, hit in zip(queries[len(probes):], hits[len(probes):], strict=True):
            check(hit == reference(q, table, stats), "corner or invalid owner mismatch", q, hit)

    for (face, yaw, pitch, label, expected), hit in zip(probes, hits[:len(probes)], strict=True):
        actual_face, value, coarse, missing = hit
        check(actual_face == face, "unexpected face")
        key = face, yaw, pitch, label
        check(repeated.setdefault(key, hit) == hit, "hold or return changed")
        if weighted:
            if label == "edge":
                edge.append(struct.unpack("<f", struct.pack("<I", value))[0])
        else:
            check((coarse, missing) == (0, 0), "unexpected page selection")
            if label == "edge":
                check(value in (3, 6), "wrong boundary coverage")
                edge.append(value)
            else:
                check(value == expected, "fixed receiver changed", key)

    result = dict(gpu_queries=len(hits), fixed_receiver_queries=len(probes), multi_resolve=timing(),
                  corner_queries=len(queries)-len(probes)-1, invalid_owner_rejected=True,
                  max_reconstruction_error_texels=max_error, repeated_queries=len(probes)-len(repeated))
    if weighted:
        check(max(abs(x-0.5) for x in edge) < 0.00001, "unstable edge")
        result.update(edge_visibility_span=max(edge)-min(edge), worst_area_error=max(errors))
    else:
        result.update(edge_visibility_span=(max(edge)-min(edge))/9,
                      edge_blocked_taps=dict(sorted(Counter(edge).items())), stable_controls=len(probes)-len(edge))
    return result
