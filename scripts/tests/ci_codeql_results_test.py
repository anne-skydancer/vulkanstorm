# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""Exercise the CodeQL batch and comparison using synthetic metadata only."""
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import ci_codeql_results as results  # noqa: E402


REPORTS = {"actions.sarif": "/language:actions", "python.sarif": "/language:python",
           "javascript.sarif": "/language:javascript-typescript", "cpp.sarif": "/language:c-cpp"}


class CodeQLBatch(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.directory = Path(tmp.name)
        self.sample = {"tool": {"driver": {"name": "CodeQL"}}, "results": [{"message": {"text": "fixture"}}],
                    "automationDetails": {"description": {"text": "original"}}}
        for name in REPORTS:
            (self.directory / name).write_text(json.dumps({"runs": [self.sample]}), encoding="utf-8")
        self.records = [dict(commit_sha="merge", ref="refs/pull/42/merge", sarif_id="current",
                             analysis_key=".github/workflows/codeql.yaml:analyze", tool={"name": "CodeQL"},
                             category=category, error="") for category in REPORTS.values()]

    def test_only_the_categories_change(self):
        results.prepare(self.directory, "pull_request")
        for name, category in REPORTS.items():
            report = json.loads((self.directory / name).read_text(encoding="utf-8"))
            self.assertEqual(report["runs"][0]["automationDetails"].pop("id"), category + "/")
            self.assertEqual(report, {"runs": [self.sample]})

    def test_only_push_omits_cpp(self):
        (self.directory / "cpp.sarif").unlink()
        for event in ("pull_request", "schedule", "workflow_dispatch"):
            with self.assertRaises(ValueError):
                results.prepare(self.directory, event)
        results.prepare(self.directory, "push")
        self.assertFalse(self.verify(self.records[:-1], "push"))

    def test_reject_empty_or_ambiguous_report(self):
        for runs in ([], [self.sample, self.sample], [{"tool": {"driver": {"name": "other"}}}]):
            (self.directory / "cpp.sarif").write_text(json.dumps({"runs": runs}), encoding="utf-8")
            with self.assertRaises(ValueError):
                results.prepare(self.directory, "pull_request")

    def verify(self, rows, event="pull_request"):
        return results.verify(event, "refs/pull/42/merge", "merge", "current", rows)

    def test_exact_batch_only(self):
        self.assertFalse(self.verify(self.records))
        self.assertEqual(self.verify([]), set(REPORTS.values()))
        for key, value in (("commit_sha", "previous"), ("ref", "refs/heads/vkstorm-release"),
                           ("category", "/language:python"), ("sarif_id", "older"),
                           ("analysis_key", "different"), ("tool", {"name": "other"})):
            rows = self.records[:-1] + [dict(self.records[-1], **{key: value})]
            self.assertEqual(self.verify(rows), {"/language:c-cpp"})
        with self.assertRaises(ValueError):
            self.verify(self.records + [dict(self.records[-1], error="processing error")])


if __name__ == "__main__":
    unittest.main()
