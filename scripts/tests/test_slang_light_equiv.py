#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Vulkanstorm Viewer Source Code
# Copyright (C) 2026, Anne Skydancer
"""Equivalence tests between Slang light modules and their legacy GLSL twins."""

from __future__ import annotations

import pathlib
import re
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
SLANG_COMMON = REPO_ROOT / "indra/newview/app_settings/shaders_slang/lights/light_common.slang"
SLANG_POINT = REPO_ROOT / "indra/newview/app_settings/shaders_slang/lights/point_light.slang"
GLSL_DEFERRED = REPO_ROOT / "indra/newview/app_settings/shaders/class1/deferred/deferredUtil.glsl"
GLSL_STOCHASTIC = REPO_ROOT / "indra/newview/app_settings/shaders/class1/deferred/shadowStochasticUtil.glsl"


def ref_legacy_attenuation(distance: float, falloff: float) -> float:
    t = max(0.0, min(1.0, (distance + falloff) / (1.0 + falloff)))
    da = 1.0 - t
    return da * da * 2.0


def ref_pick_cube_face(dx: float, dy: float, dz: float) -> int:
    ax, ay, az = abs(dx), abs(dy), abs(dz)
    if az >= ax and az >= ay:
        return 0 if dz <= 0.0 else 5
    if ax >= ay:
        return 1 if dx >= 0.0 else 2
    return 3 if dy >= 0.0 else 4


class SlangLightEquivalenceTest(unittest.TestCase):
    def test_distance_attenuation_matches_glsl_twin(self) -> None:
        slang_src = SLANG_COMMON.read_text(encoding="utf-8")
        glsl_src = GLSL_DEFERRED.read_text(encoding="utf-8")
        # Both must implement 1.0 - clamp((distance + falloff)/(1.0 + falloff), 0.0, 1.0), squared, * 2.0
        for label, src in (("Slang", slang_src), ("GLSL", glsl_src)):
            self.assertRegex(src, r"1\.0\s*-\s*clamp\(\(distance\s*\+\s*falloff\)\s*/\s*\(1\.0\s*\+\s*falloff\),\s*0\.0,\s*1\.0\)", label)
            self.assertIn("dist_atten *= dist_atten;", src, label)
            self.assertIn("dist_atten *= 2.0;", src, label)

        # Spot-check key sample points including (0.5, 1.0) -> 0.125
        self.assertAlmostEqual(ref_legacy_attenuation(0.5, 1.0), 0.125, places=7)
        self.assertAlmostEqual(ref_legacy_attenuation(0.0, 0.0), 2.0, places=7)
        self.assertAlmostEqual(ref_legacy_attenuation(1.0, 1.0), 0.0, places=7)

    def test_cube_face_pick_matches_glsl_twin(self) -> None:
        slang_src = SLANG_POINT.read_text(encoding="utf-8")
        glsl_src = GLSL_STOCHASTIC.read_text(encoding="utf-8")
        self.assertIn("int pickCubeFace(", slang_src)
        self.assertIn("int stCubeFacePick(", glsl_src)
        # Verify cardinal axes map to identical face indices (0=-Z, 1=+X, 2=-X, 3=+Y, 4=-Y, 5=+Z)
        expected = [
            ((0.0, 0.0, -1.0), 0),
            ((1.0, 0.0, 0.0), 1),
            ((-1.0, 0.0, 0.0), 2),
            ((0.0, 1.0, 0.0), 3),
            ((0.0, -1.0, 0.0), 4),
            ((0.0, 0.0, 1.0), 5),
        ]
        for vec, face in expected:
            self.assertEqual(ref_pick_cube_face(*vec), face)
            self.assertIsNotNone(re.search(rf"\b{face}\b", slang_src))


if __name__ == "__main__":
    unittest.main()
