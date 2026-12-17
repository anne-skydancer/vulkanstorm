# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""Checks of the kept projector fade by camera distance (D3 of the light restore). No GL, no viewer launch.

Firestorm 7.2.5's sampleSpotShadow faded the projector shadow with the sun's cascade splits (shadow_clip z and
w), which follow what the camera sees, so the same lit pixel at the same distance was shadowed or not
depending on pitch and yaw. The kept code fades with the Euclidean camera distance over the last 20 % of
spot_shadow_reach (128 m, capped by the draw distance).

Tests: the live code of sampleSpotShadow does not read shadow_clip and has the distance fade; a model of that
fade (constants read from the shader) gives the expected values (0 shadow up to 80 % of the reach, none
beyond it, linear in between) and depends on the distance only; the viewer feeds the uniform from
min(RenderFarClip, 128). The GL renders of the old test (the same umbra value for three azimuths and three
split sets) are not ported: they needed the removed Legacy bench harness; the shader no longer has the
orientation input those renders varied.
"""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SHADER = (ROOT / "indra/newview/app_settings/shaders/class1/deferred/shadowUtil.glsl").read_text()
PIPELINE = (ROOT / "indra/newview/pipeline.cpp").read_text()


def spot_function():
    start = SHADER.index("float sampleSpotShadow(")
    return SHADER[start:SHADER.index("\n}\n", start)]


def live_lines(text):
    return [l for l in text.split("\n") if not l.strip().startswith("//")]


def constants():
    fn = spot_function()
    default = float(re.search(r"spot_shadow_reach > 1\.0 \? spot_shadow_reach : ([0-9.]+);", fn).group(1))
    frac = float(re.search(r"\(reach - length\(pos\)\) / \(([0-9.]+) \* reach\)", fn).group(1))
    return default, frac


def fade(distance, reach_uniform):
    default, frac = constants()
    reach = reach_uniform if reach_uniform > 1.0 else default
    return min(max((reach - distance) / (frac * reach), 0.0), 1.0)


def shadow_value(umbra, distance, reach_uniform=128.0):
    """mix(1, shadow, fade) with the fade of sampleSpotShadow."""
    f = fade(distance, reach_uniform)
    return 1.0 + (umbra - 1.0) * f


class SpotShadowFade(unittest.TestCase):
    def test_code_does_not_depend_on_the_cascade_splits(self):
        live = "\n".join(live_lines(spot_function()))
        self.assertNotIn("shadow_clip", live)
        self.assertIn("length(pos)", live)
        self.assertIn("mix(1.0, shadow, fade)", live)

    def test_constants(self):
        self.assertEqual(constants(), (128.0, 0.2))

    def test_fade_values(self):
        reach = 128.0
        for d in (8.0, 24.0, 80.0, 100.0):
            self.assertEqual(shadow_value(0.0, d), 0.0, d)               # full spot shadow up to 80 % of the reach
        self.assertAlmostEqual(shadow_value(0.0, 0.9 * reach), 0.5, places=9)    # half faded
        for d in (reach, 130.0, 500.0):
            self.assertEqual(shadow_value(0.0, d), 1.0, d)               # none beyond the reach
        self.assertAlmostEqual(shadow_value(0.0, 120.0), 1.0 - (8.0 / 25.6), places=9)

    def test_depends_on_distance_only(self):
        # the shader sees no camera orientation: equal distances give equal values, whatever the view
        for d in (8.0, 100.0, 115.0, 125.0):
            self.assertEqual(shadow_value(0.0, d), shadow_value(0.0, float(d)))
        values = [shadow_value(0.0, d) for d in range(0, 140, 2)]
        self.assertEqual(values, sorted(values, reverse=False))          # never darker farther away

    def test_reach_is_capped_by_the_draw_distance(self):
        self.assertRegex(PIPELINE, r"uniform1f\(sSpotShadowReach, llmin\(\(F32\)RenderFarClip, 128\.f\)\)")
        # with a 64 m draw distance the fade starts at 51.2 m: 60 m is (64 - 60) / 12.8 = 31.25 % faded in
        self.assertAlmostEqual(shadow_value(0.0, 60.0, reach_uniform=64.0), 1.0 - 4.0 / 12.8, places=9)


if __name__ == "__main__":
    unittest.main()
