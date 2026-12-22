# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""Reject development harnesses in release runtime sources (run for vkstorm-release changes).

Standalone profiling tools and normal viewer debug facilities remain permitted.
This is a branch policy check, not a rendering correctness test.
"""
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
FORBIDDEN = re.compile(
    r"\b(?:VULKANSTORM_(?:ADV_DEBUG|CAPTURE|CLEAR_TEAL|LIST_DEBUG|MENU_DEBUG|"
    r"NO_BORDER|NO_CLIPSTACK|NO_LINEEDIT|NO_MENU|NO_NEWVIEW_HOOKS|NO_WIDGETS|"
    r"TEXT_DEBUG|TREE_DUMP|UI_DEBUG|UITEST|PARTICLE_SELFTEST|TEXTURE_DELIVERY_SELFTEST)|"
    r"LLVKUITestScene|readbackSwapchain|gl_render_ui_test_scene|gl_capture_frame_once|"
    r"FocusMemory|TextureDeliveryTest|FocusRenderProbe|RenderAlphaOITProfile|OITProfileSample|"
    r"sCompletionPending|sampleSourceMemory|accumulateSourceMemory|"
    r"getOwnedRawBytes|getPeakOwnedRawBytes|getOwnedOtherImageBytes|getDetachedRawBytes|"
    r"getCPUVertexBytes|getCPUIndexBytes|USE_TRACY_MEMORY|"
    r"VKSTORM_STOCH_COMPUTE_RESOLVE|VKS_GL_STATS|VKS_GL(?:STAT|CMP)\w*|LLGLSubmit\w+|RenderGLSubmit\w+|llglsubmitstats\w*|ProjectorShadowStats\w*|llprojectorshadowstatsapi\w*|DirectionalShadowReadout\w*|lldirectionalshadowreadout\w*)\b"
)


SWEEP_MACRO = "VKSTORM_MESH_SWEEP"
SWEEP_READBACK = re.compile(r"\b(?:readPlacement|readLook|readSlice)\b")
NOT_RELEASE = re.compile(r"\$<\$<NOT:\$<CONFIG:Release>>:" + SWEEP_MACRO)


def check_mesh_sweep(path, relative, text, failures):
    """The mesh store world sweep reads the device back: it may exist only outside Release builds.

    Every use of the macro in source sits under `#ifdef VKSTORM_MESH_SWEEP`; in CMake it is defined only through
    a generator expression that excludes Release; and the sweep's setting is declared at run time, never in settings.xml.
    """
    lines = text.splitlines()
    if path.name == "settings.xml":
        for number, line in enumerate(lines, 1):
            if "RenderMeshStoreSweep" in line:
                failures.append(f"{relative}:{number}: the mesh sweep setting must be declared at run time, not in settings.xml")
        return
    if path.suffix == ".cmake" or path.name == "CMakeLists.txt":
        for number, line in enumerate(lines, 1):
            if SWEEP_MACRO in line and not NOT_RELEASE.search(line):
                failures.append(f"{relative}:{number}: {SWEEP_MACRO} must be defined only under $<NOT:$<CONFIG:Release>>")
        return
    depth_guard = []  # stack of booleans: is this #if level the sweep guard?
    for number, line in enumerate(lines, 1):
        stripped = line.strip()
        if stripped.startswith("#if"):
            depth_guard.append(stripped.startswith("#ifdef " + SWEEP_MACRO) or stripped == "#if defined(" + SWEEP_MACRO + ")")
            continue
        if stripped.startswith("#endif"):
            if depth_guard:
                depth_guard.pop()
            continue
        if stripped.startswith("#else") or stripped.startswith("#elif"):
            if depth_guard and depth_guard[-1]:
                depth_guard[-1] = False
            continue
        inside = any(depth_guard)
        if SWEEP_MACRO in line and not stripped.startswith("#ifdef") and not inside:
            failures.append(f"{relative}:{number}: {SWEEP_MACRO} used outside an #ifdef {SWEEP_MACRO} block")
        if SWEEP_READBACK.search(line) and not inside:
            failures.append(f"{relative}:{number}: device read-back of the mesh sweep outside #ifdef {SWEEP_MACRO}")


def main():
    failures = []
    tracked = subprocess.check_output(
        ["git", "ls-files", "-z", "--", "indra"], cwd=ROOT
    ).decode("utf-8").split("\0")
    for name in sorted(filter(None, tracked)):
        path = ROOT / name
        if path.suffix not in {".cpp", ".h", ".mm", ".cmake"} and path.name not in {"settings.xml", "CMakeLists.txt"}:
            continue
        if not path.is_file():
            continue
        relative = path.relative_to(ROOT)
        text = path.read_text(encoding="utf-8", errors="replace")
        check_mesh_sweep(path, relative, text, failures)
        for number, line in enumerate(text.splitlines(), 1):
            match = FORBIDDEN.search(line)
            if match:
                failures.append(f"{relative}:{number}: development hook {match.group()}")
    if failures:
        print("\n".join(failures), file=sys.stderr)
        return 1
    print("Release runtime development-hook policy passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
