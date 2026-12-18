# SPDX-License-Identifier: GPL-3.0-or-later
"""Report the opt-in frame trace or aggregate scene evidence from the slower census."""
import argparse
import csv
import json
import math
from pathlib import Path
import struct
import sys

from replay import ATTACHED, PROJECTOR, UNKNOWN, Reader, decode, replay, require, sha


PATHS = ("cluster", "point_box", "point_screen", "spot_box", "spot_screen")


def lighting(r, row, clock, origin, previous_camera):
    done, = r.get("d")
    matrices = r.get("32f")
    w, h, mode, a, b, target_a, target_b, fade_a, fade_b = r.get("7I2f")
    require(done >= clock and mode <= 3, "invalid light pass")
    require((w > 0 and h > 0) if mode else (w == h == 0), "invalid surface")
    require(mode == 2 or not any((a, b, target_a, target_b, fade_a, fade_b)), "unexpected legacy slots")
    require(0 <= fade_a <= 1 and 0 <= fade_b <= 1, "invalid projector weight")
    # Compare every matrix bit, including any jitter. A rebase ends a held view.
    camera = sha(struct.pack("<3d32f2I", *origin, *matrices, w, h)) if mode else None
    row.update(start_steady_ms=round(clock, 4), end_steady_ms=round(done, 4),
               cpu_interval_ms=round(done-clock, 3), surface_w=w, surface_h=h, camera=camera,
               same_camera=previous_camera == camera if previous_camera and camera else None,
               local_mode=("unobserved", "unshadowed", "slots", "pool")[mode],
               slot0=a, slot1=b, target0=target_a, target1=target_b, weight0=fade_a, weight1=fade_b)
    for path in PATHS:
        counts = r.get("4I")
        require(mode or not any(counts), "light candidates outside main pass")
        for field, value in zip(("count", "order", "members", "params"), counts):
            row[path+"_"+field] = value
    for kind in ("spot", "point"):
        tiles = r.get("3I")
        require(mode == 3 or not any(tiles), "tiles without a pool")
        for field, value in zip(("tiles", "placement", "revisions"), tiles):
            row[kind+"_"+field] = value
    return camera


def pitch(forward):
    x, y, z = forward
    require(0.99 < math.hypot(x, y, z) < 1.01, "invalid camera direction")
    return round(math.degrees(math.atan2(-z, math.hypot(x, y))), 4)


def transform(m, v):
    return tuple(sum(m[4*j+i]*v[j] for j in range(4)) for i in range(4))


def trace(data, point=None):
    """Optional point is fixed in the first frame's agent coordinates, in metres."""
    r = Reader(data)
    magic, version, count = r.get("4sII")
    require((magic, version) == (b"M1VT", 1) and 0 < count <= 32768, "unknown or empty trace")
    require(len(data) == 12+944*count, "wrong trace size")
    previous_camera = None
    previous, first, last_eye, start_origin = None, None, None, None
    for frame in range(count):
        wall, clock, *origin = r.get("5d")
        sample, method, detail, alpha = r.get("2IiI")
        require(previous is None or clock >= previous, "nonmonotonic trace")
        require(alpha in (0, 1, 3, 5, 7, 15, 31), "invalid alpha decision")
        eye = r.get("3f")
        at = r.get("3f")
        up = r.get("3f")
        fov, aspect, near, far = r.get("4f")
        light = r.get("3f")
        splits = r.get("5f")
        if first is None:
            first, start_origin = clock, origin
        offset = tuple(a-b for a, b in zip(origin, start_origin))
        position = tuple(a+b for a, b in zip(eye, offset))
        row = dict(frame=frame, sample=sample, utc_ms=round(wall, 2), elapsed_ms=round(clock-first, 3),
                   dt_ms=None if previous is None else round(clock-previous, 3),
                   pitch_down_deg=pitch(at), yaw_deg=round(math.degrees(math.atan2(at[1], at[0])), 4),
                   up_z=up[2], fov_rad=fov, aspect=aspect, near=near, far=far,
                   eye_step_m=0 if last_eye is None else round(math.dist(position, last_eye), 6),
                   shadow_method=method, shadow_detail=detail, requested_stochastic=bool(alpha&2) if alpha else None,
                   alpha_route={0: "unobserved", 1: "sorted", 3: "unsupported", 5: "sorted",
                                7: "fallback", 15: "attempted", 31: "drew"}[alpha])
        last_eye, previous = position, clock
        row.update({f"split{i}": value for i, value in enumerate(splits)})
        row.update({f"light_{axis}": value for axis, value in zip("xyz", light)})
        for i in range(4):
            status, = r.get("I")
            view, proj = r.get("16f"), r.get("16f")
            require(status <= 2, "invalid cascade status")
            prefix = f"c{i}_"
            row[prefix+"status"] = ("unobserved", "rendered", "reused")[status]
            row[prefix+"matrix"] = sha(struct.pack("<32f", *view, *proj)) if status else None
            if point is not None:
                p = tuple(a-b for a, b in zip(point, offset)) + (1.,)
                clip = transform(proj, transform(view, p))
                for axis, value in zip("xyz", clip):
                    row[prefix+"ndc_"+axis] = value/clip[3] if status and abs(clip[3]) > 1e-10 else None
        previous_camera = lighting(r, row, clock, origin, previous_camera)
        yield row
    require(r.at == len(data) and r.roundtrip.hexdigest() == sha(data), "trace roundtrip")


def sampled(folder):
    """Read the pre-M1VT world samples, which do not have a per-frame time base."""
    rows = list(replay(folder))
    repairs = folder/"repairs.json"
    records = json.loads(repairs.read_bytes()) if repairs.exists() else None
    if records is not None:
        require(len(records) == len(rows), "repair count mismatch")
    for idx, row in enumerate(rows):
        if records is not None:
            rec = records[idx]
            require((rec["tick"], rec["sha256"]) == (row["tick"], row["sha256"]), "repair mismatch")
            row.update(raw_sha256=rec["source_sha256"], signed_zeros=rec["signed_zeros"])
        if not row["world"]:
            continue
        s = decode((folder/f"{row['tick']}.m1").read_bytes())
        main = [v for v, _ in s.views if v[0] == 0 and not (v[1] & (1|2|4|8|64|128))]
        row["pitch_down_deg"] = pitch(main[0][5:8]) if len(main) == 1 else None
        row["directional_cull_calls"] = sum(1 <= v[0] <= 4 for v, _ in s.views)
        row["eligible_projectors"] = sum(bool(o.lights and o.flags & PROJECTOR) for o in s.items.values())
        row["eligible_points"] = row["eligible"]-row["eligible_projectors"]
        row["unknown_casters"] = sum(bool(o.casts and o.flags & UNKNOWN) for o in s.items.values())
        row["unknown_attached"] = sum(bool(o.flags & ATTACHED and o.flags & UNKNOWN) for o in s.items.values())
    return dict(spdx="GPL-3.0-or-later", samples=rows)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("source", type=Path, help="packet folder for JSON, or angles.bin for CSV")
    p.add_argument("--point", type=float, nargs=3, help="agent-space point at the first trace frame")
    p.add_argument("--out", type=Path)
    args = p.parse_args()
    if args.point is not None and (args.source.is_dir() or not all(map(math.isfinite, args.point))):
        p.error("--point requires a trace and three finite coordinates")
    if args.source.is_dir():
        result = json.dumps(sampled(args.source), indent=2, allow_nan=False)+"\n"
        if args.out:
            args.out.write_text(result)
        else:
            print(result, end="")
    else:
        rows = list(trace(args.source.read_bytes(), args.point))
        out = args.out.open("w", newline="") if args.out else sys.stdout
        try:
            writer = csv.DictWriter(out, fieldnames=rows[0].keys())
            writer.writeheader()
            writer.writerows(rows)
        finally:
            if args.out:
                out.close()
