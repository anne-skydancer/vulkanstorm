# SPDX-License-Identifier: GPL-3.0-or-later
"""Q04 pixel check for two synchronized M1WA streams for one owner and view."""
import argparse
from itertools import zip_longest
from pathlib import Path

import numpy as np

from replay import require
from whole_report import HEADER, decode


def displays(stream):
    require(stream.read(8) == b'M1WA\x01\0\0\0', 'unknown coverage stream')
    last = None
    while header := stream.read(HEADER.size):
        frame = decode(header, stream)
        serial = frame.info['display']
        require(last is None or serial == last+1, f'missing or reordered display near {serial}')
        last = serial
        yield frame


def compare(reference, candidate):
    """Match the independent reference for this representation at each tick.
    A pixel can carry both solid (1) and forward (2) coverage. Keep both.
    """
    count = visible = 0
    for expected, seen in zip_longest(displays(reference), displays(candidate)):
        require(expected is not None and seen is not None, 'incomplete display sequence')
        serial = expected.info['display']
        require(expected.size == seen.size and all(expected.info[k] == seen.info[k]
                for k in ('display', 'frame')), f'unsynchronized reference at {serial}')
        count += 1
        visible += int(expected.pixels.size > 0)
        # Sparse comparison in both directions. Equal totals can hide
        # lost limbs, shifted fragments or a ghost of a detached object.
        for src, dst, label in ((expected, seen, 'lost'), (seen, expected, 'extra')):
            indices = dst.lookup[src.pixels]
            present = indices >= 0
            absent = int((~present).sum())
            changed = int(np.count_nonzero(src.flags[present] & ~dst.flags[indices[present]]))
            require(not (absent or changed),
                    f'display {serial} {label} {absent} pixels and {changed} coverage layers')
    require(visible, 'no visible control in the sequence')
    return count, visible


def self_test():
    from io import BytesIO
    from whole_report_test import MAGIC, display, pixel

    # Synthetic matched masks, including a fully occluded tick and a
    # foreground layer sharing a pixel with the underlying solid.
    full = [pixel(2, 4), pixel(2, 7, 3), pixel(8, 9), pixel(1, 21, 2)]
    shifted = [pixel(5, 4), pixel(5, 7, 3), pixel(11, 9), pixel(4, 21, 2)]
    def stream(parts):
        return BytesIO(MAGIC+b''.join(display(i, row) for i, row in parts))
    def sequence(middle):
        return [(1, full), (2, middle), (3, []), (4, shifted)]
    good = sequence(full)
    require(compare(stream(good), stream(sequence(full[::-1]))) == (4, 3), 'ordering dependency')
    bad = [sequence([]), sequence(full[:1]), sequence(full[:-1]), sequence(shifted),
           sequence([full[0], pixel(2, 7), *full[2:]]),
           good[:2]+[(3, full), good[3]], good[:1]+good[2:], good[:-1]]
    for rows in bad:
        try:
            compare(stream(good), stream(rows))
        except ValueError:
            continue
        raise AssertionError('accepted missing, partial, ghost or unsynchronized coverage')
    print(f'PASS matched whole-avatar masks, rejected {len(bad)} invalid sequences')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pair', nargs='*', type=Path)
    args = parser.parse_args()
    if not args.pair:
        self_test()
    elif len(args.pair) == 2:
        with args.pair[0].open('rb') as ref, args.pair[1].open('rb') as test:
            count, visible = compare(ref, test)
            print(f'PASS {count} matched displays, {visible} with visible coverage')
    else:
        parser.error('expected a reference and candidate, or no paths to exercise rejection cases')
