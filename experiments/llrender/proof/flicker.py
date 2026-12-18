# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure selected consecutive frames in the owner's local recording. No image output."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess

import numpy as np


DIGEST = "2c198d1f31a77f23c7ae57ded5733b446f5a0973f94715895192f8fee1a310e0"
W, H, FPS = 2558, 1438, 30
# First source frame (zero based), affected patch and two disjoint registration
# windows in top-left (x, y, w, h) pixels. These examples were chosen by inspection.
CASES = (
    ("doorway", 2792, (640, 738, 48, 48), (390, 548, 220, 150), (1070, 545, 410, 110)),
    ("table edge", 3190, (1032, 802, 12, 12), (1150, 700, 235, 200), (940, 510, 160, 160)),
    ("floor by wall", 5738, (1344, 992, 64, 64), (1550, 550, 170, 300), (916, 797, 180, 260)),
)


def frames(path, first, count):
    # This file is 8-bit 4:2:0 CFR with initial PTS zero. Seek to a whole second,
    # then count decoded frames. Work directly on the source luma code values.
    seconds, skip = divmod(first, FPS)
    data = subprocess.check_output([
        "ffmpeg", "-v", "error", "-nostdin", "-ss", str(seconds), "-i", str(path),
        "-map", "0:v:0", "-an", "-vf", f"trim=start_frame={skip},extractplanes=y",
        "-frames:v", str(count), "-fps_mode", "passthrough", "-f", "rawvideo", "-pix_fmt", "gray", "-"
    ])
    return np.frombuffer(data, np.uint8).reshape((count, H, W))


def registration(planes, box):
    x, y, w, h = box
    ref = planes[0, y:y+h, x:x+w].astype(np.int16)
    shifts, errors = [], []
    for other in planes[1:]:
        def error(dx, dy):
            return float(np.abs(ref-other[y+dy:y+dy+h, x+dx:x+dx+w]).mean())
        best, dx, dy = min((error(i, j), i, j) for i in range(-4, 5) for j in range(-4, 5))
        shifts.append([dx, dy])
        errors.append(round(best, 3))
    return dict(box=box, integer_shifts_px=shifts, mean_abs_error_y=errors)


def measure(planes, case):
    label, first, box, *anchors = case
    x, y, w, h = box
    roi = planes[:, y:y+h, x:x+w].astype(np.int16)
    a, b, c = roi[:3]
    # Count both bright and dark excursions. A and C must agree on each pixel.
    excursion = ((np.abs(a-c) <= 4) & (np.abs(b-a) >= 8) & (np.abs(b-c) >= 8))
    means = roi.mean(axis=(1, 2)).round(2).tolist()
    result = dict(subject=label, frames=list(range(first, first+3)), box=box,
                  mean_y=means[:3], excursions=int(excursion.sum()), pixels=w*h,
                  anchors=[registration(planes[:3], rect) for rect in anchors])
    if len(planes) > 3:
        # Include the following hold to distinguish transient changes from a sustained pulse.
        motion = [registration(planes, rect)["integer_shifts_px"] for rect in anchors]
        result.update(end_frame_inclusive=first+len(planes)-1, window_mean_y=means,
                      max_anchor_shift_px=max(abs(v) for track in motion for shift in track for v in shift))
    return result


def report(path):
    with path.open("rb") as f:
        if hashlib.file_digest(f, "sha256").hexdigest() != DIGEST:
            raise ValueError("This measurement is defined only for the pinned recording")
    return dict(spdx="GPL-3.0-or-later", sha256=DIGEST, title_version="Vulkanstorm-Release 1.0.1.82579",
                start_tag_utc="2026-12-18T08:24:44Z", width=W, height=H, fps=FPS, frame_count=5910,
                cases=[measure(frames(path, case[1], n), case)
                       for case, n in zip(CASES, (17, 3, 36), strict=True)])


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("recording", type=Path)
    p.add_argument("--out", type=Path)
    args = p.parse_args()
    result = json.dumps(report(args.recording), indent=2)+"\n"
    if args.out:
        args.out.write_text(result)
    else:
        print(result, end="")
