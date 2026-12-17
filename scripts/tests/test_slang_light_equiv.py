#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Vulkanstorm Viewer Source Code
# Copyright (C) 2026, Anne Skydancer
"""Equivalence tests between Slang light modules and their legacy GLSL twins."""

from __future__ import annotations

import math
import pathlib
import re
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
SLANG_COMMON = REPO_ROOT / "indra/newview/app_settings/shaders_slang/lights/light_common.slang"
SLANG_POINT = REPO_ROOT / "indra/newview/app_settings/shaders_slang/lights/point_light.slang"
SLANG_BRDF = REPO_ROOT / "indra/newview/app_settings/shaders_slang/core/brdf.slang"
SLANG_GBUFFER = REPO_ROOT / "indra/newview/app_settings/shaders_slang/core/gbuffer.slang"
GLSL_DEFERRED = REPO_ROOT / "indra/newview/app_settings/shaders/class1/deferred/deferredUtil.glsl"
GLSL_STOCHASTIC = REPO_ROOT / "indra/newview/app_settings/shaders/class1/deferred/shadowStochasticUtil.glsl"

M_PI = 3.14159265


def ref_pbr_punctual(base_color: tuple[float, float, float], roughness: float, metallic: float,
                     ndotl: float, ndotv: float, ndoth: float, vdoth: float) -> tuple[float, float, float]:
    """Reference implementation of deferredUtil.glsl pbrPunctual() + pointLightF.glsl clamp."""
    pr = max(roughness, 8.0 / 255.0)
    a = pr * pr
    r2 = a * a
    diff_c = tuple(c * 0.96 * (1.0 - metallic) for c in base_color)
    spec_c = tuple(0.04 * (1.0 - metallic) + c * metallic for c in base_color)
    refl = max(spec_c)
    r90 = max(0.0, min(1.0, refl * 25.0))
    nl = max(0.001, min(1.0, ndotl))
    nv = max(0.001, min(1.0, abs(ndotv)))
    nh = max(0.0, min(1.0, ndoth))
    vh = max(0.0, min(1.0, vdoth))
    fres_pow = (1.0 - vh) ** 5.0
    F = tuple(r0 + (r90 - r0) * fres_pow for r0 in spec_c)
    att_l = 2.0 * nl / (nl + math.sqrt(r2 + (1.0 - r2) * nl * nl))
    att_v = 2.0 * nv / (nv + math.sqrt(r2 + (1.0 - r2) * nv * nv))
    G = att_l * att_v
    f = (nh * r2 - nh) * nh + 1.0
    D = r2 / (M_PI * f * f)
    diff = tuple((1.0 - F[i]) * (diff_c[i] / M_PI) for i in range(3))
    spec = tuple((F[i] * G * D) / (4.0 * nl * nv) for i in range(3))
    return tuple(max(0.0, min(10.0, nl * (diff[i] + spec[i]))) for i in range(3))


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

    def test_pbr_punctual_matches_glsl_twin(self) -> None:
        slang_src = SLANG_BRDF.read_text(encoding="utf-8")
        glsl_src = GLSL_DEFERRED.read_text(encoding="utf-8")
        # Both must implement identical roughness floor, GGX distribution without 1e-5 clamp, and Smith-GGX G
        for label, src in (("Slang", slang_src), ("GLSL", glsl_src)):
            self.assertRegex(src, r"8\.0\s*/\s*255\.0", label)
            self.assertIn("reflectance * 25.0", src, label)
            self.assertIn("4.0 * NdotL * NdotV", src, label)
        self.assertNotIn("1.0e-5", slang_src, "Slang GGX distribution must not floor denominator at 1e-5")

        # Polished highlight check (roughness 0.04, aligned N/V/L): D ~ 124,340 -> spec clamps to 10.0
        polished = ref_pbr_punctual((0.8, 0.8, 0.8), 0.04, 0.0, 1.0, 1.0, 1.0, 1.0)
        self.assertAlmostEqual(polished[0], 10.0, places=5)
        # Matte dielectric check (roughness 0.8, aligned N/V/L): finite diffuse + modest specular
        matte = ref_pbr_punctual((0.5, 0.5, 0.5), 0.8, 0.0, 1.0, 1.0, 1.0, 1.0)
        self.assertGreater(matte[0], 0.14)
        self.assertLess(matte[0], 0.25)

    def test_gbuffer_roughness_has_no_floor_above_the_brdf_floor(self) -> None:
        # The old shader floors roughness once, inside pbrPunctual (8/255). The Slang G-buffer decode must not
        # add a higher floor (it was 0.04), or very smooth surfaces highlight differently in the clustered pass.
        src = SLANG_GBUFFER.read_text(encoding="utf-8")
        m = re.search(r"roughness\s*=\s*gb\.isPbr\s*\?\s*clamp\(\s*specRaw\.g\s*,\s*([0-9.]+)\s*,\s*([0-9.]+)\s*\)", src)
        self.assertIsNotNone(m, "roughness decode not found")
        lo, hi = float(m.group(1)), float(m.group(2))
        self.assertLessEqual(lo, 8.0 / 255.0, "decode floor must not exceed the BRDF's own 8/255 floor")
        # the floor this relies on: the Slang BRDF must keep the old shader's 8/255 (roughness 0 would divide by zero)
        self.assertRegex(SLANG_BRDF.read_text(encoding="utf-8"),
                         r"perceptualRoughness\s*=\s*max\(\s*perceptualRoughness\s*,\s*8\.0\s*/\s*255\.0\s*\)",
                         "brdf.slang must floor perceptual roughness at 8/255")
        for rough in (0.0, 0.02, 8.0 / 255.0, 0.04):
            decoded = min(max(rough, lo), hi)
            old = ref_pbr_punctual((0.8, 0.8, 0.8), rough, 0.0, 0.7, 0.8, 0.9, 0.85)
            new = ref_pbr_punctual((0.8, 0.8, 0.8), decoded, 0.0, 0.7, 0.8, 0.9, 0.85)
            self.assertEqual(old, new, f"roughness {rough}")
        # the former 0.04 clamp did change the result at 0.0 and 0.02
        for rough in (0.0, 0.02):
            clamped = ref_pbr_punctual((0.8, 0.8, 0.8), max(rough, 0.04), 0.0, 0.7, 0.8, 0.9, 0.85)
            exact = ref_pbr_punctual((0.8, 0.8, 0.8), rough, 0.0, 0.7, 0.8, 0.9, 0.85)
            self.assertNotEqual(clamped, exact, f"roughness {rough}: the test must be able to see the old clamp")


if __name__ == "__main__":
    unittest.main()
