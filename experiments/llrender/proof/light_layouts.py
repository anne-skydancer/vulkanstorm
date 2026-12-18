# SPDX-License-Identifier: GPL-3.0-or-later
"""Summarise the per-display projection layouts submitted by the M1 diagnostic."""
import argparse
from collections import Counter
import json
import math
from pathlib import Path
import struct

from replay import require

HEADER = struct.Struct('<I3d2I')
FACE = struct.Struct('<3I2f')
OPPOSITE = (5, 2, 1, 4, 3, 0)


def layouts(data, frames=None, live=False):
    """Only live snapshots may end partway through the final display."""
    require(data[:8] == b'M1LT\x01\0\0\0', 'Unknown layout trace')
    pos = 8
    seen = 0
    last = -math.inf
    while pos < len(data):
        if live and pos + HEADER.size > len(data):
            break
        require(pos + HEADER.size <= len(data), 'Short layout header')
        display, utc, start, end, spots, points = HEADER.unpack_from(data, pos)
        pos += HEADER.size
        require(display == seen+1 and display <= 32768 and last <= start <= end and
                all(map(math.isfinite, (utc,start,end))), 'Invalid layout clock or display')
        last = start
        if frames is not None:
            require(display <= len(frames), 'Unpaired layout')
            frame = frames[seen]
            require((round(utc,2), round(start,4), round(end,4), spots, points) ==
                    tuple(frame[k] for k in ('utc_ms','start_steady_ms','end_steady_ms','spot_tiles','point_tiles')),
                    'Layout disagrees with main trace')
        stop = pos + (spots+points)*FACE.size
        if live and stop > len(data):
            break
        require(stop <= len(data), 'Short face list')
        lamps = {}
        for lamp, code, size, fov, aspect in FACE.iter_unpack(memoryview(data)[pos:stop]):
            point, face = bool(code & 8), code & 7
            require(lamp and code < 14 and face < (6 if point else 5) and
                    0 < size <= 8192 and not size & (size-1) and 0 < aspect < math.inf and
                    (fov == 0 if point else 0 < fov < 3.1), 'Invalid tile')
            if point:
                points -= 1
            else:
                spots -= 1
            old_fov, old_aspect, sizes = lamps.setdefault((point,lamp), (fov,aspect,{}))
            require((old_fov,old_aspect)==(fov,aspect) and sizes.setdefault(face,size)==size,
                    'Conflicting face submissions')
        require(spots==points==0, 'Wrong light family')
        seen += 1
        pos = stop
        yield display, utc, start, lamps
    if frames is not None:
        require(seen == len(frames), 'Layout stream ended early')


def summarise(data, frames=None, live=False):
    counts, ratios, fovs = Counter(), Counter(), Counter()
    examples = []
    first = last = None
    for display, utc, start, lamps in layouts(data, frames, live):
        counts['displays'] += 1
        if first is None:
            first = start
        last = start
        mixed = False
        for (point,lamp), (fov,aspect,sizes) in lamps.items():
            family = 'point' if point else 'spot'
            counts[family+'_submissions'] += 1
            if not point:
                fovs[round(fov,4)] += 1
            # A width difference between opposite faces cannot create a shared seam.
            pairs = [(sizes[a],sizes[b]) for a in sizes for b in sizes if a<b and OPPOSITE[a]!=b]
            if not pairs:
                continue
            counts[family+'_adjacent'] += 1
            ratio = max(max(a,b)//min(a,b) for a,b in pairs)
            ratios[family+'_'+str(ratio)] += 1
            if ratio > 1:
                mixed = True
                counts[family+'_mixed'] += 1
                if len(examples) < 12:
                    examples.append(dict(display=display, utc_ms=round(utc,2), lamp=lamp, point=point,
                                         fov=fov, aspect=aspect, sizes=sizes))
        counts['mixed_displays'] += int(mixed)
    hz = 1000*(counts['displays']-1)/(last-first) if first is not None and last>first else None
    return dict(counts=dict(counts), ratios=dict(ratios), fov_submissions=dict(fovs),
                display_hz=hz, examples=examples)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('path', type=Path)
    parser.add_argument('--live', action='store_true')
    args = parser.parse_args()
    print(json.dumps(summarise(args.path.read_bytes(), live=args.live), indent=2))
