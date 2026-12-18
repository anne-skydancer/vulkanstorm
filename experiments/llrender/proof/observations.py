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


def summarize(path, burst=None):
    meta = json.loads((path / "observation.json").read_text())
    if meta["product"] == "Firestorm":
        if (meta["source"], meta["build"], meta["binary_sha256"]) != (ORACLE, TAG, VIEWER):
            raise ValueError("Invalid reference identity")
    elif meta["product"] != "Vulkanstorm":
        raise ValueError("Unknown observation")
    identity = dict(product=meta["product"], binary_sha256=meta["binary_sha256"],
                    stage=meta["stage"], surface=meta["surface"])
    if "world_vertex_sha256" in meta:
        identity["world_vertex_sha256"] = meta["world_vertex_sha256"]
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
    if burst:
        if len(rows) % burst:
            raise ValueError("Incomplete burst")
        series = []
        for i in range(0, len(rows), burst):
            batch = meta["frames"][i:i+burst]
            ticks = [f["source_100ns"] for f in batch]
            gaps = [(b-a)/10000 for a, b in zip(ticks, ticks[1:])]
            if min(gaps) <= 0 or any(f["size"] != batch[0]["size"] for f in batch):
                raise ValueError("Unordered burst or resize")
            digests = [f["rgb_sha256"] for f in batch]
            series.append(dict(size=batch[0]["size"], frames=len(batch), distinct=len(set(digests)),
                               sequence_sha256=hashlib.sha256("".join(digests).encode("ascii")).hexdigest(),
                               source_gaps_ms=gaps,
                               received_minus_source_ms=[(f["received_100ns"]-f["source_100ns"])/10000 for f in batch]))
        if meta["stage"] == "prelogin" and (meta["exit"] != 0 or not meta["goodbye"]):
            raise ValueError("Unclean exit")
        return dict(**identity, bursts=series)
    if "world_vertex_sha256" in meta and meta["stage"] == "prelogin":
        for field in ("goodbye", "exit", "failed_binary_loads", "cache_metadata_read"):
            identity[field] = meta[field]
    return dict(observation=path.name, **identity, frames=rows)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("folders", type=Path, nargs="+")
    p.add_argument("--out", type=Path)
    p.add_argument("--burst", type=int, choices=range(2, 13), help="Verify and summarize timed bursts")
    a = p.parse_args()
    reports = [summarize(path, a.burst) for path in a.folders]
    text = json.dumps(dict(spdx="GPL-3.0-or-later", observations=reports), indent=2) + "\n"
    if a.out:
        a.out.write_text(text, encoding="utf-8")
    else:
        print(text, end="")
