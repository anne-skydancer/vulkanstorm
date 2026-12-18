# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate the independent depth/alpha control and summarize its real GL readbacks."""
import csv
import hashlib
from itertools import product
from pathlib import Path
import subprocess

from vectors import check


MODES = ("low", "high", "separated", "relative", "reversed")
SUBJECTS = ("pbralphaV", "alphaV", "materialV")
PITCH = (20, 35, 45, 55, 58, 68, 75, 85)
YAW = (0, 23, 61)
GAPS = (-4, 0, 1, 4, 16)  # units of 1/4096 metre
STAGES = {"combined": ("vertex", "vert"), "separated": ("vertex", "vert"), "overlay": ("fragment", "frag")}


def reflection(name, obj):
    entry, = obj["entryPoints"]
    check((entry["name"], entry["stage"]) == (name, STAGES[name][0]), "floor entry")
    used = [b["binding"]["index"] for b in entry["bindings"] if b["binding"]["used"]]
    check(used == ([] if name == "overlay" else [0]), "floor bindings")
    if used:
        rows, = obj["parameters"]
        vec = rows["type"]["resultType"]
        check(rows["name"] == "rows" and rows["type"]["baseShape"] == "structuredBuffer"
              and vec["elementCount"] == 4 and vec["elementType"]["scalarType"] == "float32"
              and vec["sizes"][0]["value"] == 16, "floor row ABI")
        position, = entry["parameters"]
        check(position["binding"]["index"] == 0 and position["type"]["elementCount"] == 4
              and position["type"]["elementType"]["scalarType"] == "float32", "floor vertex ABI")


def external_vertices(repo, oracle):
    """Keep inputs from the two viewers confined to the private test directory."""
    relative = Path("indra/newview/app_settings/shaders/class1/deferred")
    hashes = {}
    for label in ("oracle", "m1"):
        files = {}
        for name in ("textureUtilV", "pbropaqueV", *SUBJECTS):
            path = relative/(name+".glsl")
            if label == "oracle":
                source = subprocess.check_output(["git", "show", f"{oracle}:{path.as_posix()}"], cwd=repo)
            else:
                source = (repo/path).read_bytes()
            files[name] = source.replace(b"\r\n", b"\n")
        hashes[label] = {k: hashlib.sha256(v).hexdigest() for k, v in files.items()}
        for name in ("pbropaqueV", *SUBJECTS):
            extra = files["textureUtilV"] if name.startswith("pbr") else b""
            Path(f"{label}-{name}.glsl").write_bytes(b"#version 460 core\n"+files[name]+b"\n"+extra)
    return hashes


def verify(compare=False):
    modes = [label+"-"+name for label in ("oracle", "m1") for name in SUBJECTS] if compare else MODES
    cases = {}
    with Path("floor-vertices.csv" if compare else "floor.csv").open(newline="") as stream:
        for record in csv.DictReader(stream):
            mode = record.pop("mode")
            row = {k: int(v) for k, v in record.items()}
            key = mode, row["pitch"], row["yaw"], row["gap_4096"]
            check(key not in cases, "duplicate floor test", key)
            cases[key] = row
            check(row["pixels"] == 128*80 and 0 <= row["rejected"] <= row["pixels"], "readback", key)
            check(row["disagreements"] == 0, "depth comparison disagrees with blended coverage", key)
            check((row["min_delta"] > 0) == (row["rejected"] == row["pixels"])
                  and (row["max_delta"] > 0) == (row["rejected"] > 0), "depth sign", key)
            if mode in ("separated", "relative", "reversed") or mode.startswith("m1-"):
                # Only the locally rebased trials keep the full quarter-mm margin.
                if row["gap_4096"] >= 4 or (row["gap_4096"] == 1 and mode in ("relative", "reversed")):
                    check(row["rejected"] == 0, "overlay lost", key)
                if row["gap_4096"] < 0:
                    check(row["rejected"] == row["pixels"], "hidden overlay leaked", key)
    check(set(cases) == set(product(modes, PITCH, YAW, GAPS)), "floor coverage")
    if compare:
        for p, a, g in product(PITCH, YAW, GAPS):
            control = cases["m1-pbralphaV", p, a, g]
            for name in SUBJECTS[1:]:
                check(cases["m1-"+name, p, a, g] == control, "alpha paths disagree", name, p, a, g)
    summary = {}
    for mode in modes:
        groups = [[cases[mode, p, a, g] for p, a in product(PITCH, YAW)] for g in GAPS]
        summary[mode] = dict(
            rejected=[sum(r["rejected"] for r in group) for group in groups],
            views_with_partial_coverage=[sum(0 < r["rejected"] < r["pixels"] for r in group)
                                         for group in groups],
            min_delta=[min(r["min_delta"] for r in group) for group in groups],
            max_delta=[max(r["max_delta"] for r in group) for group in groups])
    return dict(pitch_deg=PITCH, yaw_deg=YAW, altitude_m=3576.234375,
                gap_mm=[g*1000/4096 for g in GAPS], pixels_per_gap_per_mode=len(PITCH)*len(YAW)*128*80,
                cases=len(cases), depth_color_disagreements=0, modes=summary)
