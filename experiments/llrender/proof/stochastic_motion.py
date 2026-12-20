# SPDX-License-Identifier: GPL-3.0-or-later
"""Reproduce the two local 20 December stair checks with FFmpeg and NumPy.

python -B stochastic_motion.py <093634.mp4> <094258.mp4>
No audio, usernames, image samples or absolute paths are saved.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess

import numpy as np


OUTPUT = Path(__file__).resolve().parents[1]/'evidence/stochastic-motion.json'
FIRST = 'edf3fc07bb92ebc314a110bba03d25597f52fd2e4b207a7494cca6f921335bc3'
SECOND = '7a0d14b2e34d4bfc1f62f6b4dd176a187b6f4ec1eccc7652b7963a255b236f4e'


def require(ok, message):
    if not ok:
        raise ValueError(message)


def crop(path, digest, second, count, x, y, w, h):
    with path.open('rb') as f:
        require(hashlib.file_digest(f, 'sha256').hexdigest() == digest, 'Unexpected clip or order')
    raw = subprocess.check_output([
        'ffmpeg', '-v', 'error', '-threads', '3', '-ss', str(second), '-i', path,
        '-filter_threads', '1', '-vf', f'crop={w}:{h}:{x}:{y},extractplanes=y',
        '-fps_mode', 'passthrough', '-frames:v', str(count), '-pix_fmt', 'gray',
        '-f', 'rawvideo', '-'])
    return np.frombuffer(raw, np.uint8).reshape(count, h, w)


def rounded(n):
    return round(float(n), 3)


def residual(a):
    a = a.astype(np.float64)
    neighbors = a[:, 1:-1, :-2]+a[:, 1:-1, 2:]+a[:, :-2, 1:-1]+a[:, 2:, 1:-1]
    return a[:, 1:-1, 1:-1] - .25*neighbors


def frame_rms(a):
    return np.sqrt(np.mean(a*a, axis=(1, 2)))


def patch(z, box):
    x, y, end_x, end_y = box
    a = z[:, y:end_y, x:end_x]
    r = residual(a)
    mean = a.mean(axis=(1, 2))
    change = frame_rms(np.diff(r, axis=0))
    return dict(box=box, mean_range=[rounded(mean.min()), rounded(mean.max())],
                spatial_rms_median=rounded(np.median(frame_rms(r))),
                change_rms_median=rounded(np.median(change)),
                change_rms_p90=rounded(np.percentile(change, 90)),
                changes_over_1=int(np.sum(change > 1)),
                fraction_abs_over_8=round(float(np.mean(abs(r) > 8)), 5))


def stationary(z, box):
    x, y, end_x, end_y = box
    ref = z[:, y:end_y, x:end_x].astype(np.int16)
    # Compare each anchor with the corresponding crop of the first frame.
    # Leave subpixel movement, rotation and unobserved areas unclassified.
    costs = []
    for dy in range(-4, 5):
        for dx in range(-4, 5):
            shifted = z[0, y+dy:end_y+dy, x+dx:end_x+dx]
            costs.append(np.mean(abs(ref-shifted), axis=(1, 2)))
    alternatives = np.min(costs[:40]+costs[41:], axis=0)
    require(np.all(costs[40] < alternatives), 'Integer registration failed')
    return dict(box=box, unique_zero_offset_frames=len(z),
                min_advantage_in_mean_abs_error=rounded(np.min(alternatives-costs[40])))


def interior(path):
    # 24 s includes the end of the pan. Start one second later.
    z = crop(path, SECOND, 24, 118, 776, 846, 880, 464)[30:]
    windows = dict(upper_strip=(276, 143, 316, 185), upper_left=(205, 155, 251, 193),
                   lower_strip=(276, 220, 316, 350), lower_left=(170, 236, 255, 360),
                   above_panel=(276, 15, 316, 110), solid_step=(524, 204, 674, 288),
                   upper_core=(280, 146, 312, 178), lower_core=(280, 234, 312, 266),
                   step_core=(550, 234, 582, 266))
    return dict(sha256=SECOND, frames_inclusive=[750, 837], crop_origin=[776, 846],
                anchors={key: stationary(z, rect) for key, rect in
                         dict(rail=(341, 154, 406, 214), step=(689, 284, 808, 349)).items()},
                patches={key: patch(z, rect) for key, rect in windows.items()})


def edge(a):
    # First dark-to-light transition along each of 240 columns of the
    # diagonal glass edge. Fit the local contrast separately in each column.
    x = np.arange(200, 440)
    field = a[:400, x].astype(np.float64)
    y = (field > 80).argmax(axis=0)
    require(np.all((y > 6) & (y < 393)), 'Edge left the search window')
    c = np.arange(len(x))
    b = field[y + np.arange(-6, 7)[:, None], c]
    top, bottom = b[:3].mean(axis=0), b[-3:].mean(axis=0)
    require(np.all(bottom-top > 50), 'Edge contrast lost')
    b = (b-top)/(bottom-top)

    def crossing(t):
        i = (b > t).argmax(axis=0)
        require(np.all(i > 0), 'Missing edge threshold')
        return y+i-7+(t-b[i-1, c])/(b[i, c]-b[i-1, c])

    center = crossing(.5)
    slope, offset = np.polyfit(x, center, 1)
    return (slope*320+offset, np.mean(abs(center-x*slope-offset)),
            np.median((crossing(.9)-crossing(.1))/np.hypot(slope, 1)))


def boundary(path):
    z = crop(path, FIRST, 29, 60, 1072, 274, 928, 744)

    def window(i, j):
        mid, err, width = np.array([edge(frame) for frame in z[i:j]]).T
        return dict(frames_inclusive=[870+i, 870+j-1], columns_per_frame=240,
                    center_y_range=rounded(np.ptp(mid)),
                    median_vertical_fit_error=rounded(np.median(err)),
                    median_normal_10_90_width=rounded(np.median(width)))

    return dict(sha256=FIRST, crop_origin=[1072, 274], columns_half_open=[200, 440],
                pan=window(20, 31), hold=window(42, 60))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('first', type=Path)
    parser.add_argument('second', type=Path)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    y, x = np.indices((24, 32))
    ramp = np.repeat((x+2*y+50)[None], 4, axis=0)
    require(not np.any(residual(ramp)), 'Ramp leaked')
    ramp[:, 6, 8] += 12
    require(not np.any(np.diff(residual(ramp), axis=0)), 'Static detail became motion')
    ramp[2, 6, 8] -= 20
    require(frame_rms(np.diff(residual(ramp), axis=0))[1] > 0, 'Lost temporal variation')
    result = dict(spdx='GPL-3.0-or-later', frames_per_second=30,
                  scope='H.264 decoded 8-bit Y. Selected intervals only. Camera poses, underlying surfaces, shader decisions and encoder contributions cannot be isolated.',
                  boxes='Half-open XYXY inside each native crop. Frame numbers are zero-based. Anchors use integer translations within four pixels.',
                  metric='Residual is center Y minus mean of four axial neighbors. Spatial RMS is per frame. Change RMS uses consecutive residual differences including repeated video frames.',
                  glass_093634=boundary(args.first), glass_094258=interior(args.second))
    if args.record:
        OUTPUT.write_text(json.dumps(result, indent=2, allow_nan=False)+'\n', encoding='utf-8', newline='\n')
    require(json.loads(json.dumps(result)) == json.loads(OUTPUT.read_bytes()), 'Glass evidence differs')
    print('PASS 29 diagonal-edge frames and 88 held stair frames')


if __name__ == '__main__':
    main()
