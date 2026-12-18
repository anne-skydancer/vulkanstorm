# SPDX-License-Identifier: GPL-3.0-or-later
"""Linear sheet input to page_build.Writer.geometry, independent of the viewer."""
from collections import Counter
import math
from numbers import Real


def _scalar(value):
    if not isinstance(value,Real) or isinstance(value,bool) or not math.isfinite(value):
        raise ValueError('expected a finite scalar')
    return float(value)


def _rgb(colour):
    channels = tuple(map(_scalar,colour))
    if len(channels)!=3 or not all(0<=c<=1 for c in channels):
        raise ValueError('expected a linear RGB triplet in [0,1]')
    return channels


def transmission(alpha,k,colour):
    """Return linear RGB T. The caller supplies both alpha and k explicitly."""
    alpha,k = _scalar(alpha),_scalar(k)
    if not 0<=alpha<=1 or not 0<=k<=1:
        raise ValueError('alpha and k must be in [0,1]')
    return tuple((1-alpha)+alpha*k*c for c in _rgb(colour))


def _vertex(row):
    x,y,z,r,g,b = row
    xyz = tuple(map(_scalar,(x,y,z)))
    if any(abs(v)>3.4028234663852886e38 for v in xyz):
        raise ValueError('position outside float32 range')
    return xyz+_rgb((r,g,b))


def sheet_stream(batches):
    """Flatten [(surface_key, vertices), ...] into [x,y,z,T_r,T_g,T_b] rows.

    The hashable key must identify both logical sheet and material, e.g.
    (instance, surface, material). Use a different key for every distinct
    coincident sheet. Matching compares all six input values per vertex
    before float32 upload, with no tolerance, and pairs opposite windings
    one for one across batches. Same-winding multiplicity is preserved.
    """
    stream = []
    unmatched = Counter()
    for key,vertices in batches:
        if key is None:
            raise ValueError('missing logical sheet and material identity')
        hash(key)
        rows = iter(vertices)
        for a in rows:
            try:
                tri = _vertex(a),_vertex(next(rows)),_vertex(next(rows))
            except StopIteration:
                raise ValueError('incomplete triangle in batch') from None
            # Rotate the least vertex to the front. Its two neighbours now
            # encode winding. Repeated positions have no unambiguous winding.
            if len({v[:3] for v in tri})==3:
                i = tri.index(min(tri))
                x,y,z = tri[i:]+tri[:i]
                reverse = (key,x,z,y)
                if unmatched[reverse]:
                    unmatched[reverse] -= 1
                    continue
                unmatched[key,x,y,z] += 1
            stream.extend(map(list,tri))
    return stream
