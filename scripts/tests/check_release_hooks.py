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

# The resident code carries no recorder, no measuring code and no variant switches (doc: AGENTS.md "DO NOT FORK").
RESIDENT = re.compile(
    r"render_extract|"
    r"\bVKSTORM_(?:EXTRACT|SCHEDULE|GEOMETRY|AVATAR_PROBE|WHOLE|TEST_RIGGED_UPLOAD|TEST_WEARER)\w*|"
    r"getExecutableFilename\(\)\s*==|vulkanstorm-(?:proxy|grid|resident|demand|composite)|\bStallScope\b|"
    r"\b(?:ShadowWorkV1|VirtualCoverageV1|FixedGuardV1|WidePoseSampleV1|StaticMotionV1|CasterReuseV1|"
    r"ShadowDemandV1|ProxyCasterV1|ProxyReceiverV1|GridPlaneV1|ResidentPagesV1)\b|"
    r"experiments/"
)
SOURCE_SUFFIXES = {".cpp", ".h", ".mm", ".cmake", ".inl", ".glsl", ".vert", ".frag", ".slang"}


def main():
    failures = []
    tracked = subprocess.check_output(
        ["git", "ls-files", "-z", "--", "indra"], cwd=ROOT
    ).decode("utf-8").split("\0")
    for name in sorted(filter(None, tracked)):
        path = ROOT / name
        if path.suffix not in SOURCE_SUFFIXES and path.name not in {"settings.xml", "CMakeLists.txt"}:
            continue
        if not path.is_file():
            continue
        relative = path.relative_to(ROOT)
        for number, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            match = FORBIDDEN.search(line) or RESIDENT.search(line)
            if match:
                failures.append(f"{relative}:{number}: development hook {match.group()}")
    if failures:
        print("\n".join(failures), file=sys.stderr)
        return 1
    print("Release runtime development-hook policy passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
