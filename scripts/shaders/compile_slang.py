#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Vulkanstorm Viewer Source Code
# Copyright (C) 2026, Anne Skydancer
"""Compile and validate Vulkanstorm Slang shaders to GLSL 460 (runtime) and Vulkan SPIR-V (CI parity)."""

from __future__ import annotations

import argparse
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
MANIFEST_PATH = REPO_ROOT / "indra" / "newview" / "app_settings" / "shaders_slang" / "manifest.json"

STAGE_TO_GLSLANG = {
    "vertex": "vert",
    "fragment": "frag",
    "compute": "comp",
}


def run_cmd(cmd: list[str], label: str) -> None:
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        sys.stderr.write(f"[FAIL] {label}\nCommand: {' '.join(cmd)}\n")
        if proc.stdout:
            sys.stderr.write(proc.stdout + "\n")
        if proc.stderr:
            sys.stderr.write(proc.stderr + "\n")
        raise SystemExit(proc.returncode)


def compile_entry(
    slangc: str,
    glslang: str | None,
    spirv_val: str | None,
    include_dirs: list[pathlib.Path],
    output_dir: pathlib.Path,
    entry: dict,
    check_only: bool,
    validate_only: bool,
    tmp_dir: pathlib.Path,
) -> None:
    name = entry["name"]
    src = REPO_ROOT / "indra" / "newview" / "app_settings" / "shaders_slang" / entry["source"]
    stage = entry["stage"]
    entry_fn = entry["entry"]
    out_path = output_dir / entry["output"]

    inc_flags: list[str] = []
    for d in include_dirs:
        inc_flags.extend(["-I", str(d)])

    # 1. Compile Slang -> OpenGL 4.6 GLSL (runtime shader)
    glsl_tmp = tmp_dir / entry["output"]
    glsl_cmd = [
        slangc,
        str(src),
        "-target", "glsl",
        "-profile", "glsl_460",
        "-stage", stage,
        "-entry", entry_fn,
        "-line-directive-mode", "none",
        "-matrix-layout-column-major",
        "-fvk-use-gl-layout",
        *inc_flags,
        "-o", str(glsl_tmp),
    ]
    run_cmd(glsl_cmd, f"{name} -> GLSL 460")
    emitted = glsl_tmp.read_text(encoding="utf-8").replace("\r\n", "\n")

    # 2. Optional double-check emitted GLSL 460 with glslangValidator -G
    if glslang and stage in STAGE_TO_GLSLANG:
        run_cmd(
            [glslang, "-G", "-S", STAGE_TO_GLSLANG[stage], str(glsl_tmp)],
            f"{name} glslangValidator -G",
        )

    # 3. Compile Slang -> Vulkan 1.3 SPIR-V (CI parity gate for future vkstorm-vulkan)
    spv_tmp = tmp_dir / f"{name}.spv"
    spv_cmd = [
        slangc,
        str(src),
        "-target", "spirv",
        "-profile", "spirv_1_5",
        "-stage", stage,
        "-entry", entry_fn,
        "-matrix-layout-column-major",
        "-fvk-use-gl-layout",
        *inc_flags,
        "-o", str(spv_tmp),
    ]
    run_cmd(spv_cmd, f"{name} -> Vulkan SPIR-V 1.5")

    if spirv_val:
        run_cmd([spirv_val, "--target-env", "vulkan1.3", str(spv_tmp)], f"{name} spirv-val")

    # 4. Write or verify committed output
    if validate_only:
        if not out_path.exists():
            sys.stderr.write(f"[MISSING] Generated shader not found: {out_path.relative_to(REPO_ROOT)}\n")
            raise SystemExit(1)
        if glslang and stage in STAGE_TO_GLSLANG:
            run_cmd(
                [glslang, "-G", "-S", STAGE_TO_GLSLANG[stage], str(out_path)],
                f"{name} committed GLSL glslangValidator -G",
            )
    elif check_only:
        if not out_path.exists():
            sys.stderr.write(f"[DRIFT] Missing generated shader: {out_path.relative_to(REPO_ROOT)}\n")
            raise SystemExit(1)
        existing = out_path.read_text(encoding="utf-8").replace("\r\n", "\n")
        if existing != emitted:
            sys.stderr.write(
                f"[DRIFT] {out_path.relative_to(REPO_ROOT)} is out of date; "
                f"run 'python3 scripts/shaders/compile_slang.py' to regenerate.\n"
            )
            raise SystemExit(1)
    else:
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(emitted, encoding="utf-8", newline="\n")

    print(f"[OK] {name}: GLSL 460 + Vulkan SPIR-V 1.5 verified ({entry['output']})")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Verify exact byte-for-byte match between generated and committed GLSL")
    parser.add_argument("--validate-only", action="store_true", help="Compile Slang -> GLSL 460 + Vulkan SPIR-V and validate committed GLSL without strict version-coupled diff")
    parser.add_argument("--slangc", default=shutil.which("slangc"), help="Path to slangc executable")
    args = parser.parse_args()

    if not args.slangc:
        sys.stderr.write("error: slangc not found in PATH (pass --slangc or install Vulkan SDK / Slang)\n")
        return 2

    glslang = shutil.which("glslangValidator")
    spirv_val = shutil.which("spirv-val")

    manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
    include_dirs = [REPO_ROOT / p for p in manifest.get("includeDirs", [])]
    output_dir = REPO_ROOT / manifest["outputDir"]

    with tempfile.TemporaryDirectory(prefix="vkstorm_slang_") as td:
        tmp_dir = pathlib.Path(td)
        for entry in manifest["shaders"]:
            compile_entry(args.slangc, glslang, spirv_val, include_dirs, output_dir, entry, args.check, args.validate_only, tmp_dir)

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
