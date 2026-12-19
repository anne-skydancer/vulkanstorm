# SPDX-License-Identifier: GPL-3.0-or-later
"""Independent area visibility for an opaque scene and a receiver-facing disk."""
import json
import math
import operator

import numpy as np

import point_rays
from replay import require


def disk(radius, samples):
    """Equal-area radial strata with a golden-angle progression.

    With even counts each annulus contributes an opposite pair. A straight
    edge through the disk centre then covers half the samples, except at ties.
    """
    pairs = samples % 2 == 0
    n = samples//2 if pairs else samples
    i = np.arange(n, dtype=np.float64) + .5
    angle = i * (math.pi if pairs else math.tau) * ((math.sqrt(5)-1)/2)
    r = radius * np.sqrt(i/n)
    offsets = np.column_stack((r*np.cos(angle), r*np.sin(angle)))
    return np.concatenate((offsets, -offsets)) if pairs else offsets


def visibility(triangles, lamps, receivers, radius, samples):
    """Return float32[L,R] fractions of unobstructed area. Distances in m.

    For each receiver the disk is perpendicular to its centre ray. Each
    sampled source has its own 5 cm axial exclusion and rays end 1 mm above
    the receiver in Z. Empty clipped segments are clear. A radius of zero
    gives exact centre rays. Radiance and cosine weighting are excluded.
    """
    samples = operator.index(samples)
    require(0 < samples < 2**32 and math.isfinite(radius) and radius >= 0,
            'expected a nonnegative disk radius and positive sample count')
    if radius == 0:
        return (~point_rays.blocked(triangles, lamps, receivers)).astype(np.float32)
    return point_rays.trace(triangles, lamps, receivers, disk(radius, samples))


def rectangle(x0, x1, y0, y1, height):
    v = np.array([[x0, y0, height], [x1, y0, height], [x1, y1, height], [x0, y1, height]])
    return v[[[0, 1, 2], [0, 2, 3]]]


def clear_fraction(cut):
    """Visible fraction of a unit disk beyond x=cut."""
    x = max(-1., min(1., cut))
    return (math.acos(x)-x*math.sqrt(1-x*x))/math.pi


def checks():
    lamp = np.array([[0., 0., 2.]])
    floor = np.array([[0., 0., 0.]])
    radius = .125
    samples = 4096

    def edge(cut, h):
        return rectangle(-2., cut, -2., 2., h)

    def query(mesh):
        return float(visibility(mesh, lamp, floor, radius, samples)[0, 0])

    # At height h a vertical ray bundle samples a disk of radius R*h/2.
    # Translate lamp and receiver together. Every diagonal pair is vertical.
    cuts = np.linspace(-1., 1., 65)
    points = np.zeros((len(cuts), 3))
    points[:, 0] = -cuts*radius/2
    analytic = np.array([clear_fraction(x) for x in cuts])
    convergence = []
    errors = []
    for count in (16, 64, 256, samples):
        actual = np.diag(visibility(edge(0., 1.), points+lamp, points, radius, count))
        require(actual[len(cuts)//2] == .5 and np.all(np.diff(actual) <= 0), 'edge coverage')
        delta = analytic-actual
        rms = math.sqrt(float(np.mean(delta**2)))
        peak = float(np.max(abs(delta)))
        require(not convergence or rms < convergence[-1]['rms'], 'edge convergence')
        convergence.append(dict(samples=count, rms=rms, peak=peak))
    errors.append(convergence[-1]['peak'])
    # Keep a fixed lateral separation and bring the blocker down to the
    # receiver. Visibility on the dark side of the edge must approach zero.
    contact = []
    for h in (1.5, 1., .5, .25, .1):
        actual = query(edge(.02, h))
        errors.append(abs(actual-clear_fraction(.02/(radius*h/2))))
        contact.append(actual)
    require(contact[0] > contact[1] > contact[2] > contact[3] == contact[4] == 0.,
            'contact hardening')
    # A 12.5 mm square covers the centre ray but only 4% / pi of the area.
    a = .1*radius/2
    small = rectangle(-a, a, -a, a, 1.)
    vis = query(small)
    errors.append(abs(vis-(1-.04/math.pi)))
    require(point_rays.blocked(small, lamp, floor)[0, 0] and 0 < vis < 1, 'small blocker')
    require(max(errors) < .003, 'disk integral')

    # Rotate the emitter, blocker and sightline together. Their projected
    # overlap is unchanged only if the disk follows the sightline.
    rotate = np.array([[.8, 0., .6], [0., 1., 0.], [-.6, 0., .8]])
    shift = np.array([245000., 325000., 3576.])
    wall = edge(.025, 1.)
    expected = query(wall)
    tilted = visibility(wall@rotate.T+shift, lamp@rotate.T+shift, floor+shift, radius, samples)
    require(tilted[0, 0] == expected, 'translated oblique disk')

    lamps = np.concatenate((lamp, lamp+[1., 0., 0.]))
    receivers = np.concatenate((floor, floor+[-.01, 0., 0.], floor+[1., 0., 0.]))
    binary = visibility(small, lamps, receivers, 0., 16)
    require(binary.dtype == np.float32 and
            np.array_equal(binary, ~point_rays.blocked(small, lamps, receivers)), 'zero radius')
    for n in (15, 16):
        first = visibility(wall, lamps, receivers, radius, n)
        again = visibility(wall[::-1, ::-1]+shift, lamps+shift, receivers+shift, radius, n)
        require(first.dtype == np.float32 and first.shape == (2, 3) and np.array_equal(first, again),
                'sample ordering, translation or winding')
    require(visibility(wall[:0], lamps, receivers, radius, 16).min() == 1, 'empty scene')
    return dict(samples=samples, max_abs_error=max(errors), contact=contact, small_blocker=vis,
                edge_cuts=len(cuts), edge_errors=convergence)


if __name__ == '__main__':
    point_rays.checks()
    print(json.dumps(checks(), indent=2))
