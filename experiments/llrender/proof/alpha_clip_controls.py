# SPDX-License-Identifier: GPL-3.0-or-later
"""Local replay of three 20 December clips. No media or paths are written to the report."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess

import numpy as np

from stochastic_motion import FIRST, SECOND, frame_rms, require, rounded


DIGESTS = {"093634": FIRST, "094258": SECOND,
           "151626": "a1923fb7da9a17fc8f3ee120c8918f5dc5a8b44ddf25e7bc7a3bf305c5e34ed1"}
OUTPUT = Path(__file__).resolve().parents[1] / "evidence/alpha-clip-controls.json"


def decode(path, start, stop, box=None):
    """Native 30 Hz, half-open frame interval. Only the small hair clip needs colour."""
    cmd = ["ffmpeg", "-nostdin", "-v", "error", "-ss", str(start/30), "-i", path, "-an"]
    shape = (stop-start, 466, 552, 3)
    if box:
        x, y, w, h = box
        cmd += ["-vf", f"crop={w}:{h}:{x}:{y},extractplanes=y"]
        shape = (stop-start, h, w)
    cmd += ["-fps_mode", "passthrough", "-frames:v", str(stop-start), "-f", "rawvideo",
            "-pix_fmt", "gray" if box else "rgb24", "-"]
    result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    require(result.returncode == 0 and len(result.stdout) == np.prod(shape), "Check FFmpeg and input dimensions")
    return np.frombuffer(result.stdout, np.uint8).reshape(shape)


def residual(z, r=1):
    return z[:, r:-r, r:-r] - .25*(z[:, :-2*r, r:-r] + z[:, 2*r:, r:-r] +
                                    z[:, r:-r, :-2*r] + z[:, r:-r, 2*r:])


def registered(path, box, start, stop, anchor):
    # Approximate integer translation only. Search every fourth pixel then refine locally.
    x, y, w, h = box
    data = decode(path, start, stop, (x-24, y-24, w+48, h+48)).astype(np.float32)
    ref = data[anchor-start, 24:-24:2, 24:-24:2]
    frames, offsets = [], []
    for frame in data:
        def cost(p):
            i, j = p
            return np.abs(frame[j:j+h:2, i:i+w:2] - ref).mean()
        i, j = min(((i, j) for j in range(0, 49, 4) for i in range(0, 49, 4)), key=cost)
        px, py = min(((u, v) for v in range(max(0, j-3), min(49, j+4))
                      for u in range(max(0, i-3), min(49, i+4))), key=cost)
        frames.append(frame[py:py+h, px:px+w])
        offsets.append(max(abs(px-24), abs(py-24)))
    return np.stack(frames), np.array(offsets)


def blurred_match(early, late):
    # Test the direction of the change, without assuming the viewer applies this kernel.
    source, target = early.mean(0), late.mean(0)[8:-8, 8:-8]
    target -= target.mean()
    errors = []
    for r in (0, 2):
        prediction = np.mean([source[8+i:source.shape[0]-8+i, 8+j:source.shape[1]-8+j]
                              for i in range(-r, r+1) for j in range(-r, r+1)], axis=0)
        prediction -= prediction.mean()
        gain = np.sum(prediction * target) / np.sum(prediction * prediction)
        errors.append(rounded(np.sqrt(np.mean((gain * prediction - target)**2))))
    return errors


def paintings(path, early, late, anchor, boxes):
    start, stop = early[0], late[1]+1
    windows = (slice(0, early[1]-start+1), slice(late[0]-start, None))
    result = {}
    for label, box in boxes.items():
        z, offsets = registered(path, box, start, stop, anchor)
        require(offsets.max() < 24, "Registration reached search boundary")
        y = z.mean((1, 2))
        detail = frame_rms(residual(z, 3))
        pair = [rounded(np.median(detail[w])) for w in windows]
        first, second = (z[w] for w in windows)
        result[label] = dict(box=box, mean_y=[rounded(np.median(y[w])) for w in windows],
                             detail_rms=pair, change_percent=rounded(100*(pair[1]/pair[0]-1)),
                             error_identity_and_5x5=blurred_match(first, second),
                             late_step_rms=rounded(np.median(frame_rms(np.diff(residual(second), axis=0)))),
                             max_shift_px=[int(offsets[w].max()) for w in windows])
    return dict(early=early, late=late, anchor=anchor, patches=result)


def hair(path):
    rgb = decode(path, 566, 601).astype(np.float64)
    y = rgb @ np.array([.2126, .7152, .0722])
    hp = residual(y)
    result = {}
    for name, x, top, size in (("highlight", 23, 173, 32), ("wide", 8, 168, 64),
                               ("adjacent", 50, 215, 32), ("dark", 230, 190, 32),
                               ("forehead", 156, 361, 32), ("grass", 432, 287, 32)):
        # Residual indices start one pixel inside the original frame.
        def patch(dx, dy):
            i, j = x-1+dx, top-1+dy
            return hp[:, j:j+size, i:i+size]
        z = patch(0, 0)
        step = np.diff(z, axis=0)
        best = np.min([frame_rms(z[1:]-patch(dx, dy)[:-1])
                       for dy in range(-4, 5) for dx in range(-4, 5)], axis=0)
        m = y[2:4, top:top+size, x:x+size].mean((1, 2))
        result[name] = dict(box=[x, top, size, size], step_rms=rounded(np.median(frame_rms(step))),
                            best_step_rms=rounded(np.median(best)), best_over_7=int(np.sum(best > 7)),
                            pair_568_569_mean=[rounded(v) for v in m],
                            pair_568_569_over_or_equal_12=int(np.sum(np.abs(step[2]) >= 12)))
    return dict(frames=[566, 600], patches=result)


def fringe(path, start, last):
    # Search inward from each side. Do not mix in widths censored by the ten-pixel cap.
    green = decode(path, start, last+1)[:, 190:291, :, 1].astype(np.float32)
    result = {}
    for side, g in (("left", green), ("right", green[:, :, ::-1])):
        x = (g < 72).argmax(axis=2)
        i, j = np.nonzero((x > 20) & (x < 250))
        x = x[i, j]
        bg = np.median(g[i[:, None], j[:, None], x[:, None]-np.arange(12, 21)], axis=1)
        eligible = (bg > 165) & (g[i, j, x+3] < 75) & (g[i, j, x+6] < 75)
        exterior = g[i[:, None], j[:, None], x[:, None]-np.arange(1, 11)]
        width = (bg[:, None]-exterior > 38).cumprod(axis=1).sum(axis=1)
        use = eligible & (width >= 4) & (width < 10)
        result[side] = dict(eligible=int(eligible.sum()), rows_4_to_9=int(use.sum()),
                            outer_mod4=np.bincount((x[use]-width[use]) % 4, minlength=4).tolist(),
                            edge_mod4=np.bincount(x[use] % 4, minlength=4).tolist())
    return dict(frames=[start, last], sides=result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("clips", nargs=3, type=Path, metavar="MP4", help="093634, 094258, 151626 in order")
    parser.add_argument("--record", action="store_true", help="Write the aggregate instead of checking it")
    args = parser.parse_args()
    for path, digest in zip(args.clips, DIGESTS.values()):
        with path.open("rb") as f:
            require(hashlib.file_digest(f, "sha256").hexdigest() == digest, "Incorrect clip or order")
    a, b, c = args.clips
    observations = dict(
        spdx="GPL-3.0-or-later", sha256=DIGESTS, fps=30,
        scope="Decoded screen video only. Intervals inclusive and zero-based. Native boxes x,y,width,height.",
        glass_093634_recovery=paintings(a, [749, 752], [771, 780], 780, dict(
            lower_exposed=(1020, 618, 66, 100), lower_covered=(1128, 828, 84, 108),
            middle=(1512, 412, 132, 88), bolt=(1302, 496, 94, 86))),
        glass_093634_loss=paintings(a, [824, 827], [846, 852], 847, dict(
            lower_exposed=(942, 768, 94, 58), lower_covered=(1080, 898, 76, 108),
            middle=(1460, 552, 94, 94), bolt=(1666, 184, 106, 108))),
        glass_094258_first=paintings(b, [471, 475], [483, 493], 480, dict(
            blue=(1710, 160, 452, 262), middle=(1316, 518, 110, 190), bracket=(1440, 806, 104, 144))),
        glass_094258_second=paintings(b, [599, 607], [633, 660], 648, dict(
            blue_left=(1680, 334, 138, 178), blue_bottom=(1960, 556, 224, 118),
            middle=(1032, 708, 130, 296), bolt=(1056, 172, 132, 142))),
        hair_151626=hair(c), fringe_151626=[fringe(c, 828, 841), fringe(c, 906, 934)])
    if args.record:
        OUTPUT.write_text(json.dumps(observations, indent=2, allow_nan=False)+"\n", encoding="utf-8", newline="\n")
    require(json.loads(json.dumps(observations)) == json.loads(OUTPUT.read_bytes()), "Clip evidence differs")
    print("PASS four painting comparisons, six hair and control patches, two silhouette intervals")


if __name__ == "__main__":
    try:
        main()
    except OSError:
        raise SystemExit("Local replay requires three readable clips, FFmpeg and an accessible evidence file") from None
