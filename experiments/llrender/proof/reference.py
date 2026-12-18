# SPDX-License-Identifier: GPL-3.0-or-later
"""Produce a content-free M0 receipt from one owner session and two login observations."""
import argparse
from datetime import datetime
import json
from pathlib import Path
import re
import statistics
import xml.etree.ElementTree as ET

from distribution import PACKAGE, VIEWER
from inventory import TAG, ORACLE
from observations import summarize
from replay import require

SETTINGS = ("RenderAvatarMaxComplexity", "RenderAvatarMaxNonImpostors", "RenderLocalLightCount",
            "RenderQualityPerformance", "RenderShadowDetail", "RenderShadowResolutionScale",
            "RenderShaderCacheEnabled", "RenderDeferred", "RenderReflectionProbeDetail",
            "RenderFarClip", "RenderGlow", "RenderAvatarLODFactor", "RenderVolumeLODFactor")


def whitelist(path):
    out = {}
    root = ET.parse(path).find("map")
    for key, child in zip(root, list(root)[1:]):
        if key.tag == "key" and key.text in SETTINGS:
            for field, value in zip(child, list(child)[1:]):
                if field.tag == "key" and field.text == "Value" and value.tag in ("real", "integer", "boolean"):
                    out[key.text] = float(value.text)
    return out


def log(path, world=False):
    data = path.read_text(errors="replace")
    require("STATE_LOGIN_SHOW --> STATE_LOGIN_WAIT" in data and "Goodbye!" in data, "incomplete run")
    require(("--> STATE_STARTED" in data) == world, "wrong session")
    require("AutoLogin to FALSE" in data, "unknown login mode")
    require("GL_RENDERER:" in data and "GL_VERSION:" in data, "missing GL identity")
    result = {
        "device": re.search(r"GL_RENDERER:\s*([^\r\n]+)", data)[1].strip(),
        "gl": re.search(r"GL_VERSION:\s*([^\r\n]+)", data)[1].strip(),
        "cache_metadata_read": "Loading shader cache metadata" in data,
        "cache_metadata_written": "Persisting shader cache metadata" in data,
        "failed_binary_loads": data.count("Failed to load cached binary for shader:"),
        "goodbye": True,
    }
    if world:
        match = re.search(r"(?m)^(\S+) .*--> STATE_STARTED", data)
        start = datetime.fromisoformat(match[1])
        series = [[int((datetime.fromisoformat(t)-start).total_seconds()), float(fps)] for t, fps in
                  re.findall(r"(?m)^(\S+) .*display_stats : FPS: ([0-9.]+) SESSION JITTER", data[match.end():])]
        vals = [row[1] for row in series]
        result.update(seconds_since_started_and_display_fps=series,
                      min_median_max=[min(vals), statistics.median(vals), max(vals)])
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("session", type=Path)
    p.add_argument("login", type=Path)
    p.add_argument("--out", type=Path, required=True)
    args = p.parse_args()
    base = Path("private/APPDATA/Firestorm_x64")
    live = args.session/base
    cold = args.login/base/"logs/Firestorm.old"
    warm = args.login/base/"logs/Firestorm.log"
    rows = [summarize(args.login/str(i)) for i in range(2)]
    for row, name, path in zip(rows, ("cold", "warm"), (cold, warm)):
        require(row["product"] == "Firestorm" and row["stage"] == "prelogin", "not a reference")
        row.update(phase=name, **log(path))
        require(row["cache_metadata_read"] == (name == "warm"), "cache state mismatch")
        require([f["size"] for f in row["frames"]] == [[1280,800]]*2+[[1024,768]]*2+[[1280,800]]*2,
                "unexpected resize")
    evidence = dict(spdx="GPL-3.0-or-later", build=TAG, source=ORACLE, package_sha256=PACKAGE,
                    binary_sha256=VIEWER, prelogin=rows, world=log(live/"logs/Firestorm.log", True),
                    saved_overrides_only=whitelist(live/"user_settings/settings.xml"))
    args.out.write_text(json.dumps(evidence, indent=2, allow_nan=False)+"\n")
    print("M0", evidence["world"]["min_median_max"], evidence["saved_overrides_only"])


if __name__ == "__main__":
    main()
