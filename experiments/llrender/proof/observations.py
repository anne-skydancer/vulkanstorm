# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate private capture receipts and produce numeric summaries without UI content."""
import argparse
import hashlib
import json
from pathlib import Path

import numpy as np
from PIL import Image

from distribution import VIEWER
from inventory import ORACLE, TAG


def summarize(path):
    meta = json.loads((path / "observation.json").read_text())
    if meta["product"] == "Firestorm":
        if (meta["source"], meta["build"], meta["binary_sha256"]) != (ORACLE, TAG, VIEWER):
            raise ValueError("Invalid reference identity")
    elif meta["product"] != "Vulkanstorm":
        raise ValueError("Unknown observation")
    rows = []
    previous = None
    for row in meta["frames"]:
        name = row["file"]
        if Path(name).name != name or not name.endswith(".png"):
            raise ValueError("Expected local PNG")
        with Image.open(path / name) as frame:
            if frame.mode != "RGB" or list(frame.size) != row["size"]:
                raise ValueError("Surface changed")
            if hashlib.sha256(frame.tobytes()).hexdigest() != row["rgb_sha256"]:
                raise ValueError("Pixel digest mismatch")
            current = np.asarray(frame, dtype=np.int16)
        sample = dict(rgb_sha256=row["rgb_sha256"], size=row["size"])
        if previous is not None and current.shape == previous.shape:
            delta = np.abs(current - previous)
            peak = delta.max(axis=2)
            sample.update(previous_mean_abs_rgb8=round(float(delta.mean()), 4),
                          previous_changed_pct=round(float(100*(peak > 0).mean()), 4),
                          previous_above_8_pct=round(float(100*(peak > 8).mean()), 4),
                          previous_p99_max_channel=int(np.percentile(peak, 99)))
        rows.append(sample)
        previous = current
    if len(rows) < 2:
        raise ValueError("Need repeat observations")
    return dict(observation=path.name, product=meta["product"], binary_sha256=meta["binary_sha256"],
                stage=meta["stage"], surface=meta["surface"], frames=rows)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("folders", type=Path, nargs="+")
    p.add_argument("--out", type=Path)
    a = p.parse_args()
    reports = [summarize(path) for path in a.folders]
    text = json.dumps(dict(spdx="GPL-3.0-or-later", observations=reports), indent=2) + "\n"
    if a.out:
        a.out.write_text(text, encoding="utf-8")
    else:
        print(text, end="")
