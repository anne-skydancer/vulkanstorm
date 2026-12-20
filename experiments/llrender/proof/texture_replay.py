# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the GL 4.6 texture submission change to the M4 scene and lamp receipts."""
import argparse
import json
import os
from pathlib import Path

import lamp_replay
import mixed_world


def compare(module, room, changed):
    expected = json.loads(module.OUT.read_bytes())
    if not room:
        expected.pop('recorded')
    result = module.run(room)
    # Keep historical source fingerprints and timing evidence intact.
    # Only the listed dispatch and texture submission headers may differ.
    before, after = (doc.pop('source_sha256_lf') for doc in (expected, result))
    if before.keys() != after.keys() or {p for p in before if before[p] != after[p]} - changed:
        raise RuntimeError(f'{module.__name__}: unrelated input changes')
    for doc in (result, expected):
        for case in ('public', 'recorded') if room else ('public',):
            if module is mixed_world:
                doc[case].pop('timing')
            else:
                for method in doc[case]['methods'].values():
                    method.pop('timing_ms')
    differences = [k for k in result.keys() | expected.keys() if result.get(k) != expected.get(k)]
    if differences:
        raise RuntimeError(f'{module.__name__}: changed results {differences}')
    print('PASS', module.__name__, 'historical outputs, controls and shader hashes', flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--room',type=Path,help='Optional six-pose observation with M1LT sources')
    args = parser.parse_args()
    room = args.room.resolve(strict=True) if args.room else None
    temp = lamp_replay.TMP
    temp.mkdir(parents=True,exist_ok=True)
    os.environ['TMP'] = os.environ['TEMP'] = os.environ['TMPDIR'] = str(temp)
    compare(mixed_world,room,{'gl46/api.h','gl46/device.h','gl46/raster.h','gl46/mixed_queue.h'})
    compare(lamp_replay,room,{'gl46/mixed_queue.h','gl46/lamp_queue.h'})
