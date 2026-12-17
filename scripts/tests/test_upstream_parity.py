# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""Tests of scripts/light/check_upstream_parity.py: the tree agrees with Firestorm 7.2.5, and the check fails
when a guarded function, file or allowed hunk is edited."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "light"))
import check_upstream_parity as P  # noqa: E402

PIPELINE = "indra/newview/pipeline.cpp"
POINT_LIGHT = P.SHADERS + "class3/deferred/pointLightF.glsl"
SHADOW_UTIL = P.SHADERS + "class1/deferred/shadowUtil.glsl"


class Parity(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        P.ensure_tag()

    def setUp(self):
        self._orig = P.our_text
        self._enforced = P.llvolume_enforced
        self.edits = {}
        P.our_text = lambda path, root=P.ROOT: self.edits[path] if path in self.edits else self._orig(path, root)

    def tearDown(self):
        P.our_text = self._orig
        P.llvolume_enforced = self._enforced

    def problems(self):
        return P.check_all()[0]

    def test_tree_agrees_with_the_tag(self):
        self.assertEqual(self.problems(), [])

    def test_edit_of_a_guarded_function_fails(self):
        text = self._orig(PIPELINE)
        fn = P.extract_function(text, "LLPipeline::renderShadow")
        self.assertIsNotNone(fn)
        edited = fn.replace("{\n", "{\n    int parity_test_edit = 0; (void)parity_test_edit;\n", 1)
        self.assertNotEqual(edited, fn)
        self.edits[PIPELINE] = text.replace(fn, edited)
        found = self.problems()
        self.assertTrue(any("LLPipeline::renderShadow" in p for p in found), found)

    def test_edit_of_a_kept_hunk_fails(self):
        text = self._orig(PIPELINE)
        fn = P.extract_function(text, "LLPipeline::generateSunShadow")
        self.edits[PIPELINE] = text.replace(fn, fn.replace("stage L3", "stage L9", 1))
        found = self.problems()
        self.assertTrue(any("LLPipeline::generateSunShadow" in p for p in found), found)

    def test_edit_of_a_frozen_shader_fails(self):
        self.edits[POINT_LIGHT] = self._orig(POINT_LIGHT) + "// edit\n"
        found = self.problems()
        self.assertTrue(any("pointLightF.glsl" in p for p in found), found)

    def test_new_hunk_in_a_mixed_shader_fails(self):
        self.edits[SHADOW_UTIL] = self._orig(SHADOW_UTIL) + "float parity_test_edit;\n"
        found = self.problems()
        self.assertTrue(any("shadowUtil.glsl" in p and "not allowed" in p for p in found), found)

    def test_retiring_an_allowed_hunk_fails(self):
        old = P.tag_text(SHADOW_UTIL)
        self.edits[SHADOW_UTIL] = old   # all of our hunks gone: the list is stale
        found = self.problems()
        self.assertTrue(any("is gone or edited" in p for p in found), found)

    def test_hunk_mechanism(self):
        old = "a\nb\nc\nd\ne\nf\n"
        new = "a\nB\nc\nd\ne\nf\nx\n"
        allowed = [("one", len(r), len(a), P.digest(r, a)) for r, a in P.hunks(old, new)]
        self.assertEqual(len(allowed), 2)
        self.assertEqual(P.compare("t", old, new, allowed), [])
        self.assertTrue(P.compare("t", old, new.replace("x", "y"), allowed))
        self.assertTrue(P.compare("t", old, new, allowed[:1]))
        self.assertTrue(P.compare("t", old, old, allowed))

    def test_llvolume_pending_then_enforced(self):
        path = P.LLVOLUME
        self.edits[path] = (self._orig(path) or "") + "// edit\n"
        P.llvolume_enforced = lambda: False
        self.assertEqual(self.problems(), [])
        P.llvolume_enforced = lambda: True
        found = self.problems()
        self.assertTrue(any(path in p for p in found), found)
        # the tag's own text is not the tag plus the fixes: the listed hunks are missing
        self.edits[path] = P.tag_text(path)
        found = self.problems()
        self.assertTrue(any("is gone or edited" in p for p in found), found)


if __name__ == "__main__":
    unittest.main()
