# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure the lamp-table orbits and doorway in one private 30 Hz recording."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess

import numpy as np

from flicker import FPS, H, W, frames, registration

DIGEST = "b485d360f89e231b2a0e3c5d1387423f930895eaa45259305b3a4fec4ed83618"
WIDTH, HEIGHT = 800, 600
# Elapsed seconds, centre and semi-axes in 320 x 240 previews of the first crop.
# Hand-marked table outlines, interpolated independently of the colour measurement.
# Apparent aspect is a foreshortening proxy. It cannot supply a camera transform.
OUTLINES = (
    (4,171,126,132,39), (5,157,126,122,36), (6,151,126,114,34), (7,147,132,103,33),
    (8,149,132,105,34), (9,158,134,115,37), (10,169,134,112,35), (11,170,130,91,28),
    (12,172,129,104,32), (13,172,127,110,34),
    (17,171,134,111,76), (18,170,136,111,77), (19,175,139,112,80), (20,168,149,114,82),
    (21,158,150,119,84), (22,150,145,116,85), (23,144,140,113,88), (24,144,135,112,89),
    (25,151,124,111,91), (26,161,123,111,90), (27,169,129,111,90), (28,172,134,110,91),
    (29,172,142,111,93), (30,168,153,115,94), (31,159,153,118,98), (35.6,159,153,118,98),
)
# After the pivot only a portion of the rim is visible. Keep this control separate.
RETURN = ((36.2,116,128,121,31), (36.7,112,126,121,31), (37.5,105,125,121,31), (38,105,125,121,31))


def crop(path, start, end, left, top):
    sec, skip = divmod(start, FPS)
    args = ["ffmpeg", "-nostdin", "-v", "error", "-ss", str(sec), "-i", str(path),
            "-map", "0:v:0", "-an", "-frames:v", str(end-start), "-fps_mode", "passthrough",
            "-vf", f"trim=start_frame={skip},crop={WIDTH}:{HEIGHT}:{left}:{top}",
            "-pix_fmt", "yuv420p", "-f", "rawvideo", "-"]
    with subprocess.Popen(args, stdout=subprocess.PIPE) as p:
        size = WIDTH*HEIGHT
        for index in range(start, end):
            raw = np.frombuffer(p.stdout.read(size*3//2), np.uint8)
            if raw.size != size*3//2:
                raise ValueError(f"Short frame at {index}")
            yield index, raw[:size].reshape(HEIGHT, WIDTH), raw[size:].reshape(2, HEIGHT//2, WIDTH//2)
        if p.wait():
            raise ValueError("Video decode failed")


def coverage(y, uv, ellipse, side):
    cx, cy, rx, ry = ellipse
    rows, cols = HEIGHT//side, WIDTH//side
    yy, xx = np.ogrid[side/2:HEIGHT:side, side/2:WIDTH:side]
    r2 = ((xx-cx)/rx)**2 + ((yy-cy)/ry)**2
    ring = (r2 >= 0.80**2) & (r2 <= 1.12**2)
    # Use non-overlapping source blocks. No RGB conversion or resampling.
    blocks = y.reshape(rows, side, cols, side).transpose(0, 2, 1, 3)[ring]
    u, v = uv.reshape(2, rows, side//2, cols, side//2).transpose(0, 1, 3, 2, 4)[:, ring].mean((2, 3))
    low, high = blocks.min((1, 2)), blocks.max((1, 2))
    flat = ((low >= 50) & (high <= 108) & (high-low <= 5) &
            (u >= 118) & (u <= 126) & (v >= 129) & (v <= 136))
    return float(flat.mean())


def sweep(path, start, end, offset=(880, 400), outlines=OUTLINES):
    times, *attributes = np.array(outlines).T
    values, ratios = [], []
    for index, y, uv in crop(path, start, end, *offset):
        ellipse = [np.interp(index/FPS, times, a)*WIDTH/320 for a in attributes]
        ratios.append(ellipse[3]/ellipse[2])
        values.append([coverage(y, uv, ellipse, size) for size in (8, 4)])
    large, small = np.array(values).T
    return dict(first=start, last=end-1, count=len(values), crop_origin=offset,
                apparent_height_over_width=[round(f(ratios), 2) for f in (min, max)],
                frames_8px_at_1_2_3_percent=[int((large >= t/100).sum()) for t in (1, 2, 3)],
                frames_4px_at_2_percent=int((small >= 0.02).sum()),
                peak_8px_percent=round(float(100*large.max()), 2), first_peak=start+int(large.argmax()))


def doorway(path):
    planes = frames(path, 1794, 5)
    def patch(x, y):
        return dict(box=[x, y, 96, 96], mean_y=planes[:, y:y+96, x:x+96].mean((1, 2)).round(2).tolist())

    # Locate the right part of the diagonal independently in 17 vertical strips.
    # Maximize the 12-row mean step in the temporal difference, then fit a line.
    delta = planes[1:4].mean(0)-planes[0]
    xs = np.arange(1180, 1821, 40)
    ys = []
    for x in xs:
        col = delta[680:1280, x-8:x+8].mean(1)
        means = np.convolve(col, np.ones(12)/12, mode="valid")
        ys.append(680+12+int(np.argmax(means[12:]-means[:-12])))
    slope, intercept = np.polyfit(xs, ys, 1)
    error = np.array(ys) - (xs*slope+intercept)
    return dict(first=1794, last=1798, below=patch(1060, 1020), above=patch(1510, 980),
                anchors=[registration(planes, box) for box in ((1020,540,500,130),(1880,994,244,198))],
                edge=dict(x=xs.tolist(), y=ys, slope=round(float(slope), 5),
                          vertical_rms_px=round(float(np.sqrt(np.mean(error**2))), 2)))


def second_table(path):
    # Match the lower silhouette, not the avatar or the pedestal. These two
    # frames have lateral motion. Fit each arc independently at three Y cuts.
    cases = []
    for frame, x, y in zip((5387, 5388), (1700, 1765), frames(path, 5387, 2), strict=True):
        widths, rms = [], []
        for cut in (23, 24, 25):
            row = np.flatnonzero(y[850, x-150:x+150] <= cut)
            widths.append(int(row[-1]-row[0]+1))
            mask = y[840:918, x-105:x+105] <= cut
            if not mask.any(0).all() or mask[-1].any():
                raise ValueError("Shadow edge outside window")
            bottom = 917-np.argmax(mask[::-1], axis=0)
            u = np.linspace(-1, 1, len(bottom))
            fit = np.polyval(np.polyfit(u, bottom, 3), u)
            rms.append(round(float(np.sqrt(np.mean((fit-bottom)**2))), 2))
        cases.append(dict(frame=frame, center_x=x, width_at_row_850_px=widths, vertical_rms_px=rms))
    return dict(cuts_y=[23, 24, 25], arcs=cases)


def report(path):
    with path.open("rb") as f:
        if hashlib.file_digest(f, "sha256").hexdigest() != DIGEST:
            raise ValueError("The crops, times and colour ranges are specific to the pinned recording")
    return dict(spdx="GPL-3.0-or-later", sha256=DIGEST, title_version="Vulkanstorm-Release 1.0.1.82579",
                start_tag_utc="2026-12-18T09:18:50Z", width=W, height=H, fps=FPS, frame_count=13549,
                shallow=sweep(path, 120, 390), steep=sweep(path, 510, 930),
                steep_hold=sweep(path, 930, 1068),
                partial_return=sweep(path, 1086, 1140, (740, 120), RETURN),
                doorway=doorway(path), second_table=second_table(path))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("recording", type=Path)
    p.add_argument("--out", type=Path)
    args = p.parse_args()
    result = json.dumps(report(args.recording), indent=2, allow_nan=False)+"\n"
    if args.out:
        args.out.write_text(result, encoding="utf-8", newline="\n")
    else:
        print(result, end="")
