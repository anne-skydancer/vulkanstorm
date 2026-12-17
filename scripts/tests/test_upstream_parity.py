# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""Tests of scripts/light/check_upstream_parity.py: the tree agrees with Firestorm 7.2.5, and the check fails
when a guarded function, file or allowed hunk is edited, moved or lost, and the fetch fallback leaves the
checkout alone."""
import subprocess
import sys
import tempfile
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
        self.edits = {}
        P.our_text = lambda path, root=None: self.edits[path] if path in self.edits else self._orig(path, root)

    def tearDown(self):
        P.our_text = self._orig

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
        self.assertTrue(any("is gone, edited or moved" in p for p in found), found)

    def test_hunk_mechanism(self):
        old = "a\nb\nc\nd\ne\nf\n"
        new = "a\nB\nc\nd\ne\nf\nx\n"
        allowed = [("one", len(r), len(a), P.digest(r, a, c)) for r, a, c in P.hunks(old, new)]
        self.assertEqual(len(allowed), 2)
        self.assertEqual(P.compare("t", old, new, allowed), [])
        self.assertTrue(P.compare("t", old, new.replace("x", "y"), allowed))
        self.assertTrue(P.compare("t", old, new, allowed[:1]))
        self.assertTrue(P.compare("t", old, old, allowed))

    def test_hunk_is_pinned_to_its_place(self):
        # the same one-line deletion at another place does not match the allowance of the first
        old = "a\n\nb\nc\n\nd\n"
        first = "a\nb\nc\n\nd\n"     # the blank line before b is gone
        second = "a\n\nb\nc\nd\n"    # the blank line before d is gone
        allowed = [("blank", len(r), len(a), P.digest(r, a, c)) for r, a, c in P.hunks(old, first)]
        self.assertEqual(P.compare("t", old, first, allowed), [])
        found = P.compare("t", old, second, allowed)
        self.assertTrue(any("not allowed" in p for p in found) and any("moved" in p for p in found), found)

    def test_binary_edit_is_reported(self):
        old = "a\nb\n"
        found = P.compare("x", old, old + "\0 // edit\n", [])
        self.assertTrue(found, found)

    def test_changed_text_without_hunks_is_reported(self):
        orig = P.hunks
        P.hunks = lambda old, new: []
        try:
            found = P.compare("x", "a\n", "b\n", [])
        finally:
            P.hunks = orig
        self.assertTrue(any("no change" in p for p in found), found)

    def test_diff_failure_is_not_a_pass(self):
        orig = P.git

        class Failed:
            returncode = 129
            stdout = b""
            stderr = b"boom"
        P.git = lambda *a, **k: Failed()
        try:
            with self.assertRaises(RuntimeError):
                P.hunks("a\n", "b\n")
        finally:
            P.git = orig

    def test_floors(self):
        floor, mixed, funcs = P.FROZEN_FLOOR, P.EXPECTED_MIXED_FILES, P.EXPECTED_FUNCTIONS
        try:
            P.FROZEN_FLOOR = 10 ** 6
            self.assertTrue(any("frozen files" in p for p in self.problems()))
            P.FROZEN_FLOOR = floor
            P.EXPECTED_MIXED_FILES = mixed + 1
            self.assertTrue(any("mixed files" in p for p in self.problems()))
            P.EXPECTED_MIXED_FILES = mixed
            P.EXPECTED_FUNCTIONS = funcs + 1
            self.assertTrue(any("functions in the list" in p for p in self.problems()))
        finally:
            P.FROZEN_FLOOR, P.EXPECTED_MIXED_FILES, P.EXPECTED_FUNCTIONS = floor, mixed, funcs

    def test_new_shadow_shader_fails(self):
        with tempfile.TemporaryDirectory() as d:
            folder = Path(d, P.SHADERS + "class1/deferred")
            folder.mkdir(parents=True)
            (folder / "myNewShadowF.glsl").write_text("void main(){}\n")
            (folder / "cloudShadowMapF.glsl").write_text("void main(){}\n")   # kept (L2)
            (folder / "newLightF.glsl").write_text("void main(){}\n")        # not a shadow shader
            self.assertEqual(P.new_shadow_shaders(d), [P.SHADERS + "class1/deferred/myNewShadowF.glsl"])

    def test_overloads_and_new_functions_are_guarded(self):
        text = self._orig(PIPELINE)
        fn = P.extract_function(text, "LLPipeline::stateSort")
        self.assertGreaterEqual(fn.count("LLPipeline::stateSort("), 2)
        for name in ("unlinkDrawable", "updateCull", "updateGeom", "markVisible", "markMoved", "markTextured",
                     "markRebuild", "stateSort", "shiftObjects", "releaseScreenBuffers", "refreshCachedSettings",
                     "cleanup"):
            self.assertIn("LLPipeline::" + name, P.FUNCTIONS)
        self.assertIn("LLViewerShaderMgr::loadShadersDeferred", P.FUNCTIONS)
        edited = text.replace(fn, fn.replace("{\n", "{\n    int parity_test_edit = 0; (void)parity_test_edit;\n"))
        self.edits[PIPELINE] = edited
        self.assertTrue(any("stateSort" in p for p in self.problems()))


def run(*args, cwd):
    subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@t", "-c", "commit.gpgsign=false", *args],
                   cwd=cwd, check=True, capture_output=True)


def out(*args, cwd):
    return subprocess.run(["git", *args], cwd=cwd, check=True, capture_output=True, text=True).stdout


class FetchFallback(unittest.TestCase):
    """The tag is not in the checkout: it is fetched into a throwaway repository and the checkout is not touched."""
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        base = Path(self.tmp.name)
        self.source, self.work = base / "source", base / "work"
        for d in (self.source, self.work):
            d.mkdir()
            run("init", "-q", cwd=d)
        (self.source / "x.glsl").write_text("tag text\n")
        run("add", "x.glsl", cwd=self.source)
        run("commit", "-q", "-m", "tagged", cwd=self.source)
        run("tag", "T", cwd=self.source)
        for i in range(3):
            (self.work / "f.txt").write_text(f"{i}\n")
            run("add", "f.txt", cwd=self.work)
            run("commit", "-q", "-m", f"c{i}", cwd=self.work)
        self.saved = (P.ROOT, P.TAG, P.TAG_URL, P.FETCH_TRIES)
        P.ROOT, P.TAG, P.TAG_URL = self.work, "T", self.source.as_uri()
        P.reset_tag_source()
        self.sleep = P.time.sleep
        P.time.sleep = lambda s: None

    def tearDown(self):
        P.reset_tag_source()
        P.time.sleep = self.sleep
        P.ROOT, P.TAG, P.TAG_URL, P.FETCH_TRIES = self.saved
        P.tag_text.cache_clear()
        self.tmp.cleanup()

    def state(self):
        return (out("rev-list", "--count", "HEAD", cwd=self.work), out("for-each-ref", cwd=self.work),
                (self.work / ".git" / "shallow").exists(), out("count-objects", "-v", cwd=self.work))

    def test_fetch_leaves_the_checkout_alone(self):
        before = self.state()
        P.ensure_tag()
        self.assertEqual(P.tag_text("x.glsl"), "tag text\n")
        self.assertEqual(self.state(), before)
        self.assertEqual(before[0].strip(), "3")
        self.assertFalse(before[2])

    def test_tag_in_the_checkout_is_used_directly(self):
        run("fetch", "-q", "--no-tags", self.source.as_uri(), "+refs/tags/T:refs/tags/T", cwd=self.work)
        P.ensure_tag()
        self.assertIsNone(P._tag_git_dir)
        self.assertEqual(P.tag_text("x.glsl"), "tag text\n")

    def test_failed_fetch_retries_then_stops(self):
        P.TAG_URL = (Path(self.tmp.name) / "missing").as_uri()
        calls = []
        orig = P.subprocess.run

        def counting(cmd, *a, **k):
            if "fetch" in cmd:
                calls.append(cmd)
            return orig(cmd, *a, **k)
        P.subprocess.run = counting
        try:
            with self.assertRaises(SystemExit):
                P.ensure_tag()
        finally:
            P.subprocess.run = orig
        self.assertEqual(len(calls), P.FETCH_TRIES)


if __name__ == "__main__":
    unittest.main()
