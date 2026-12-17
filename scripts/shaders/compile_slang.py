#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Vulkanstorm Viewer Source Code
# Copyright (C) 2026, Anne Skydancer
"""Compile and validate Vulkanstorm Slang shaders to GLSL 460 (runtime) and Vulkan SPIR-V (CI parity)."""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
SLANG_ROOT = REPO_ROOT / "indra" / "newview" / "app_settings" / "shaders_slang"
MANIFEST_PATH = SLANG_ROOT / "manifest.json"
HASH_PREFIX = "// vkstorm-slang-sha256: "

STAGE_TO_GLSLANG = {
    "vertex": "vert",
    "fragment": "frag",
    "compute": "comp",
}


def compute_sources_sha256(src: pathlib.Path, entry: dict) -> str:
    """Hash the entry shader, manifest entry, and all .slang modules so any source edit invalidates the stamp."""
    h = hashlib.sha256()
    h.update(json.dumps(entry, sort_keys=True).encode("utf-8"))
    for path in sorted(SLANG_ROOT.rglob("*.slang")):
        rel = path.relative_to(SLANG_ROOT).as_posix()
        h.update(rel.encode("utf-8"))
        h.update(b"\0")
        h.update(path.read_text(encoding="utf-8").replace("\r\n", "\n").encode("utf-8"))
        h.update(b"\0")
    h.update(src.relative_to(SLANG_ROOT).as_posix().encode("utf-8"))
    return h.hexdigest()


def normalize_glsl(text: str, source_sha: str) -> str:
    """Normalize line endings, strip trailing whitespace/blank EOF lines, and stamp source SHA-256."""
    lines = [line.rstrip() for line in text.replace("\r\n", "\n").splitlines()]
    while lines and lines[-1] == "":
        lines.pop()
    # Keep #version as line 1 (required by GLSL), place the source-hash stamp on line 2,
    # and alias Vulkan's gl_VertexIndex/gl_InstanceIndex to OpenGL 4.6 Core gl_VertexID/gl_InstanceID.
    insert_at = 1 if (lines and lines[0].startswith("#version")) else 0
    header = [f"{HASH_PREFIX}{source_sha}"]
    joined = "\n".join(lines)
    if "gl_VertexIndex" in joined:
        header.append("#define gl_VertexIndex gl_VertexID")
    if "gl_InstanceIndex" in joined:
        header.append("#define gl_InstanceIndex gl_InstanceID")
    lines[insert_at:insert_at] = header
    return "\n".join(lines) + "\n"


def extract_stamp(text: str) -> str | None:
    for line in text.replace("\r\n", "\n").splitlines()[:5]:
        if line.startswith(HASH_PREFIX):
            return line[len(HASH_PREFIX):].strip()
    return None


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
    output_dir: pathlib.Path | None,
    entry: dict,
    check_only: bool,
    strict_diff: bool,
    tmp_dir: pathlib.Path,
) -> None:
    name = entry["name"]
    src = SLANG_ROOT / entry["source"]
    stage = entry["stage"]
    entry_fn = entry["entry"]
    validate_only = entry.get("validateOnly", False)
    out_name = entry.get("output", f"{name}.glsl")
    out_path = output_dir / out_name if output_dir is not None else None   # validation-only entries need none
    if out_path is None and not validate_only:
        raise SystemExit(f"manifest: '{name}' emits GLSL but the manifest has no outputDir")
    source_sha = compute_sources_sha256(src, entry)

    inc_flags: list[str] = []
    for d in include_dirs:
        inc_flags.extend(["-I", str(d)])

    # 1. Compile Slang -> OpenGL 4.6 GLSL (runtime shader)
    glsl_tmp = tmp_dir / out_name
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
    emitted = normalize_glsl(glsl_tmp.read_text(encoding="utf-8"), source_sha)
    glsl_tmp.write_text(emitted, encoding="utf-8", newline="\n")

    # 2. Double-check emitted GLSL 460 with glslangValidator -G
    if glslang and stage in STAGE_TO_GLSLANG:
        run_cmd(
            [glslang, "-G", "-S", STAGE_TO_GLSLANG[stage], "-o", str(tmp_dir / f"{name}.gl.spv"), str(glsl_tmp)],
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

    # 4. Write or verify zero drift against committed output (validation-only entries commit nothing)
    if validate_only:
        pass
    elif check_only:
        if not out_path.exists():
            sys.stderr.write(f"[DRIFT] Missing generated shader: {out_path.relative_to(REPO_ROOT)}\n")
            raise SystemExit(1)
        existing = out_path.read_text(encoding="utf-8").replace("\r\n", "\n")
        if extract_stamp(existing) != source_sha:
            sys.stderr.write(
                f"[DRIFT] {out_path.relative_to(REPO_ROOT)} source hash mismatch; "
                f"run 'python3 scripts/shaders/compile_slang.py' to regenerate.\n"
            )
            raise SystemExit(1)
        if glslang and stage in STAGE_TO_GLSLANG:
            run_cmd(
                [glslang, "-G", "-S", STAGE_TO_GLSLANG[stage], "-o", str(tmp_dir / f"{name}.committed.gl.spv"), str(out_path)],
                f"{name} committed GLSL glslangValidator -G",
            )
        if strict_diff and existing != emitted:
            sys.stderr.write(
                f"[DRIFT] {out_path.relative_to(REPO_ROOT)} differs from freshly emitted GLSL; "
                f"run 'python3 scripts/shaders/compile_slang.py' to regenerate.\n"
            )
            raise SystemExit(1)
    else:
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(emitted, encoding="utf-8", newline="\n")

    print(f"[OK] {name}: GLSL 460 + Vulkan SPIR-V 1.5 verified ({out_name})")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Verify committed GLSL matches Slang source hash and compiles cleanly without writing")
    parser.add_argument("--strict-diff", action="store_true", help="With --check, also require byte-for-byte identical GLSL output")
    parser.add_argument("--slangc", default=shutil.which("slangc"), help="Path to slangc executable")
    args = parser.parse_args()

    if not args.slangc:
        sys.stderr.write("error: slangc not found in PATH (pass --slangc or install Vulkan SDK / Slang)\n")
        return 2

    glslang = shutil.which("glslangValidator")
    spirv_val = shutil.which("spirv-val")

    manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
    include_dirs = [REPO_ROOT / p for p in manifest.get("includeDirs", [])]
    output_dir = REPO_ROOT / manifest["outputDir"] if "outputDir" in manifest else None

    with tempfile.TemporaryDirectory(prefix="vkstorm_slang_") as td:
        tmp_dir = pathlib.Path(td)
        for entry in manifest["shaders"]:
            compile_entry(args.slangc, glslang, spirv_val, include_dirs, output_dir, entry, args.check, args.strict_diff, tmp_dir)

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
