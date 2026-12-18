# SPDX-License-Identifier: GPL-3.0-or-later
"""Summarize the three-launch control and the opt-in/disabled M1 runs."""
import argparse
import json
from pathlib import Path
from PIL import Image
import numpy as np
from observations import summarize
from replay import replay, require


def summary(folder, product, expected, enabled):
    result = summarize(folder)
    meta = json.loads((folder/"observation.json").read_text())
    require(meta["product"] == product and meta["runs_before"] == expected and
            meta["exit"] == 0 and meta["goodbye"] and meta["stage"] == "prelogin", "bad launch")
    require(meta["cache_metadata_read"] == (expected != 0), "unexpected cache state")
    require([f["size"] for f in meta["frames"]] == [[1280,800]]*2+[[1024,768]]*2+[[1280,800]]*2,
            "wrong resize")
    require((folder/"packets").exists() == enabled, "unexpected packet directory")
    for key in ("runs_before", "cache_metadata_read", "failed_binary_loads", "cache_files",
                "cache_bytes", "elapsed_s", "exit", "goodbye"):
        result[key] = meta[key]
    if enabled:
        packets = list(replay(folder/"packets"))
        require(packets == list(replay(folder/"packets")) and len(packets) >= 2 and
                all(x["widgets"] and not x["world"] for x in packets), "invalid startup trace")
        result["packets"] = [{k: row[k] for k in ("tick", "size", "widgets", "sha256")} for row in packets]
    return result


def compare(a, b):
    # The login page embeds web content and a blinking caret. Report exact matches as observed.
    def frames(folder):
        for f in sorted(folder.glob("client-*.png")):
            with Image.open(f) as image:
                yield np.asarray(image, dtype=np.int16)
    exact, pixels = [], []
    for i, x in enumerate(frames(a)):
        for j, y in enumerate(frames(b)):
            if x.shape != y.shape:
                continue
            changed = int((x != y).any(axis=2).sum())
            pixels.append(changed)
            if not changed:
                exact.append([i, j])
    return dict(pairs=len(pixels), exact_pairs=exact, min_changed=min(pixels), max_changed=max(pixels))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("firestorm", "record", "disabled"):
        p.add_argument(name, type=Path)
    p.add_argument("--out", type=Path, required=True)
    a = p.parse_args()
    control = [summary(a.firestorm/str(i), "Firestorm", i, False) for i in range(3)]
    capture = [summary(a.record/str(i), "Vulkanstorm", i, True) for i in range(2)]
    disabled = summary(a.disabled/"0", "Vulkanstorm", 0, False)
    require(len({x["binary_sha256"] for x in capture+[disabled]}) == 1, "mismatched viewer builds")
    result = dict(spdx="GPL-3.0-or-later", reference=control, recorded=capture, disabled=disabled,
                  cold_recorded_vs_disabled=compare(a.record/"0", a.disabled/"0"),
                  cold_reference_vs_recorded=compare(a.firestorm/"0", a.record/"0"),
                  startup_packet_match=capture[0]["packets"] == capture[1]["packets"])
    a.out.write_text(json.dumps(result, indent=2)+"\n")
    for key in ("cold_recorded_vs_disabled", "cold_reference_vs_recorded", "startup_packet_match"):
        print(key, result[key])
