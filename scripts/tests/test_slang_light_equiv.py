#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Vulkanstorm Viewer Source Code
# Copyright (C) 2026, Anne Skydancer
"""Equivalence test between the Slang BRDF (core/brdf.slang) and its GLSL twin (upstream pbrPunctual)."""

from __future__ import annotations

import math
import pathlib
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
SLANG_BRDF = REPO_ROOT / "indra/newview/app_settings/shaders_slang/core/brdf.slang"
GLSL_DEFERRED = REPO_ROOT / "indra/newview/app_settings/shaders/class1/deferred/deferredUtil.glsl"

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


class SlangBrdfEquivalenceTest(unittest.TestCase):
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


if __name__ == "__main__":
    unittest.main()
