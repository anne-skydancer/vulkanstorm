# SPDX-License-Identifier: GPL-3.0-or-later
"""Group Tracy zone times by enclosing CPU display. Never sum parents with children."""
import argparse
import csv
import hashlib
import io
import json
from pathlib import Path
import subprocess

import numpy as np

from replay import require


def summary(ns):
    ms = np.asarray(ns, dtype=float)/1e6
    require(len(ms) > 0 and min(ms) >= 0, "missing or reversed intervals")
    return dict(n=len(ms), mean=round(float(ms.mean()), 4),
                **{f"p{q}": round(float(np.percentile(ms, q)), 4) for q in (50, 95, 99)},
                maximum=round(float(ms.max()), 4))


def cpu(tool, path, label):
    output = subprocess.check_output([tool, "-u", "-f", label, path], timeout=120)
    rows = csv.DictReader(io.StringIO(output.decode("utf8", errors="replace")))
    hits = [(int(r["ns_since_start"]), int(r["exec_time_ns"]), r["thread"])
            for r in rows if r["name"] == label]
    require(len({t for _, _, t in hits}) == 1, "expected one display thread")
    return np.array(sorted((s, s+d, d) for s, d, _ in hits), dtype=np.int64)


def grouped(zones, windows):
    # The CPU stamps for GPU scopes describe submission. GPU timestamps give
    # their duration. Never compare a CPU timestamp directly to a GPU timestamp.
    a, b, cost = zones.T
    x, y, _ = windows.T
    require(np.all(b >= a) and np.all(cost >= 0) and np.all(b[:-1] <= a[1:]), "overlapping or reversed zones")
    require(np.all(y[:-1] <= x[1:]), "overlapping windows")
    idx = np.searchsorted(x, a, side="right")-1
    inside = (idx >= 0) & (b <= y[idx])
    durations = np.zeros(len(x), dtype=np.int64)
    np.add.at(durations, idx[inside], cost[inside])
    count = np.bincount(idx[inside], minlength=len(x))
    return dict(calls=int(inside.sum()), excluded=int((~inside).sum()),
                per_observed_display_ms=summary(durations[count > 0])), count


def report(path, exporter, gpu):
    display = cpu(exporter, path, "df Display")
    main = cpu(exporter, path, "display - 2")
    require(len(main) == len(display) and np.all(grouped(main, display)[1] == 1), "missing main view")
    with path.open("rb") as f:
        digest = hashlib.file_digest(f, "sha256").hexdigest()
    result = dict(spdx="GPL-3.0-or-later", trace_sha256=digest, display_ms=summary(display[:, 2]),
                  display_start_interval_ms=summary(np.diff(display[:, 0])), cpu={}, gpu={})
    for label in ("LLPipeline::generateSunShadow", "LLPipeline::renderShadow",
                  "LLPipeline::renderDeferredLighting", "LLClusteredLighting::dispatchAndRender"):
        entries = cpu(exporter, path, label)
        result["cpu"][label] = grouped(entries, display)[0]
        if label == "LLPipeline::generateSunShadow":
            cost, count = grouped(entries, main)
            require(np.all(count == 1), "ambiguous main shadow call")
            result["cpu"]["main_shadow_generation"] = cost
    selected = {"generateSunShadow", "shadow simple", "shadow alpha", "renderDeferredLighting",
                "alpha stochastic accumulation", "clustered point lights (Slang)", "shadow stochastic resolve"}
    output = subprocess.check_output([gpu, path], timeout=120)
    entries = {name: [] for name in selected}
    for r in csv.DictReader(io.StringIO(output.decode("utf8", errors="replace")), delimiter="\t"):
        if r["name"] in selected:
            entries[r["name"]].append((int(r["cpu_start"]), int(r["cpu_end"]),
                                       int(r["gpu_end"])-int(r["gpu_start"])))
    for label, rows in sorted(entries.items()):
        if not rows:
            continue
        zones = np.array(sorted(rows), dtype=np.int64)
        result["gpu"][label] = grouped(zones, display)[0]
        if label == "generateSunShadow":
            cost, count = grouped(zones, main)
            require(np.all(count <= 1), "ambiguous GPU shadow call")
            result["gpu"]["main_shadow_generation"] = cost
    require("main_shadow_generation" in result["gpu"], "missing GPU shadow data")
    return result


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("trace", type=Path)
    p.add_argument("--exporter", type=Path, required=True)
    p.add_argument("--gpu", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    a = p.parse_args()
    a.out.write_text(json.dumps(report(a.trace, a.exporter, a.gpu), indent=2)+"\n")
