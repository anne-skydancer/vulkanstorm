# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure two fixed screen landmarks at three manually identified avatar transitions."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess

import numpy as np


OUTPUT = Path(__file__).resolve().parents[1] / 'evidence/avatar-framing.json'
SHAPE = (1409, 378, 296)
# Zero-based presentation order. The transition labels come from visual review.
PAIRS = ((369, 'loss', [201, 197]), (509, 'restored', [238, 238]), (576, 'loss', [197, 197]))


def last_dark_run(frame, y0, y1, x0, x1, threshold):
    """Return absolute [start, end) rows of the final qualifying run."""
    dark = np.median(frame[y0:y1, x0:x1], axis=1) < threshold
    edges = np.flatnonzero(np.diff(np.r_[False, dark, False]))
    for start, end in reversed(edges.reshape(-1, 2)):
        if end - start >= 2:
            return y0 + int(start), y0 + int(end)
    raise ValueError('no qualifying landmark run')


def measure(frames, index):
    y = frames[index]
    _, bottom = last_dark_run(y, 0, 106, 40, 140, 64)
    top, _ = last_dark_run(y, 242, 305, 97, 145, 74)
    return dict(frame=index, truss_bottom_exclusive=bottom, pedestal_top=top, gap_px=top-bottom)


def report(clip):
    with clip.open('rb') as source:
        digest = hashlib.file_digest(source, 'sha256').hexdigest()
    decoded = subprocess.run(
        ['ffmpeg', '-v', 'error', '-i', str(clip.resolve()), '-an', '-vf', 'extractplanes=y',
         '-fps_mode', 'passthrough', '-f', 'rawvideo', '-'],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if decoded.returncode or decoded.stderr:
        raise ValueError('ffmpeg reported a decode error')
    frames = np.frombuffer(decoded.stdout, dtype=np.uint8).reshape(SHAPE)
    transitions = []
    for first, label, expected in PAIRS:
        pair = [measure(frames, first), measure(frames, first+1)]
        if [row['gap_px'] for row in pair] != expected:
            raise ValueError(f'landmark spacing mismatch at frames {first} and {first+1}')
        transitions.append(dict(manual_transition=label, measurements=pair,
                                change_px=pair[1]['gap_px']-pair[0]['gap_px']))
    return dict(
        spdx='GPL-3.0-or-later', source_sha256=digest, luma_shape_frames_rows_columns=SHAPE,
        method=[
            'Zero-based presentation order, decoded 8-bit Y plane. Row and column intervals exclude the end.',
            'Use the final run of at least two consecutive rows below each median threshold.',
            'Truss bottom is the exclusive end of the run in Y[0:106,40:140] with row median below 64.',
            'Pedestal top is the first row of the run in Y[242:305,97:145] with row median below 74.',
            'Gap is pedestal top minus truss bottom in screen pixels. Change is after minus before.',
        ],
        scope='Manual transition labels. These measurements describe screen framing only.',
        transitions=transitions)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('clip', type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--record', action='store_true', help='write the anonymous aggregate')
    mode.add_argument('--verify', action='store_true', help='check the existing aggregate (default)')
    args = parser.parse_args()
    text = json.dumps(report(args.clip), indent=2, allow_nan=False) + '\n'
    if args.record:
        OUTPUT.write_text(text, encoding='utf-8', newline='\n')
    if OUTPUT.read_text(encoding='utf-8') != text:
        raise SystemExit('clip hash or landmark measurements changed')
    print('PASS 3 transition pairs, 6 landmark gaps and clip SHA-256')
