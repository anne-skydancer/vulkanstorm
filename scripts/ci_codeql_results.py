# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""Keep CodeQL language categories stable and check the processed batch for this run."""
import json
import os
from pathlib import Path
import subprocess
import sys
import time
from urllib.parse import urlencode

# The action names the reports after the extractors, not the language aliases.
LANGUAGES = {"actions": "actions", "python": "python", "javascript": "javascript-typescript", "cpp": "c-cpp"}
ANALYSIS_KEY = ".github/workflows/codeql.yaml:analyze"


def categories(event):
    return {f"{name}.sarif": f"/language:{language}" for name, language in LANGUAGES.items()
            if event != "push" or name != "cpp"}


def prepare(directory, event):
    """Use the former matrix categories in one upload. Never submit a partial set."""
    expected = categories(event)
    reports = {p.name: p for p in directory.glob("*.sarif") if not p.name.endswith((".quality.sarif", ".csra.sarif"))}
    if reports.keys() != expected.keys():
        raise ValueError(f"Expected {sorted(expected)}, found {sorted(reports)}")
    for name, category in expected.items():
        path = reports[name]
        document = json.loads(path.read_text(encoding="utf-8"))
        runs = document.get("runs", [])
        if len(runs) != 1 or runs[0]["tool"]["driver"]["name"] != "CodeQL":
            raise ValueError(f"Expected one CodeQL run in {name}")
        # A trailing slash separates the category from the optional run ID.
        runs[0].setdefault("automationDetails", {})["id"] = category + "/"
        path.write_text(json.dumps(document, separators=(",", ":"), allow_nan=False), encoding="utf-8")
        print(f"Prepared {category}")


def analyses(repository, upload):
    query = urlencode({"sarif_id": upload})
    path = f"repos/{repository}/code-scanning/analyses?{query}"
    return json.loads(subprocess.check_output(["gh", "api", path], timeout=30))


def verify(event, ref, sha, upload, rows):
    """An earlier upload on the same ref or commit must never satisfy this run."""
    expected = set(categories(event).values())
    received = set()
    for row in rows:
        if (row.get("sarif_id") == upload and row.get("commit_sha") == sha and row.get("ref") == ref
                and row.get("tool", {}).get("name") == "CodeQL" and row.get("analysis_key") == ANALYSIS_KEY):
            category = row["category"]
            if row.get("error"):
                raise ValueError(f"GitHub could not process {category}")
            received.add(category)
    return expected - received


def main():
    event = os.environ["GITHUB_EVENT_NAME"]
    if sys.argv[1] == "prepare":
        prepare(Path(os.environ["REPORTS"]), event)
        return
    if sys.argv[1] != "verify":
        sys.exit("Expected prepare or verify")
    upload = os.environ["SARIF_ID"]
    if not upload:
        sys.exit("Missing CodeQL upload ID")
    sha = os.environ["GITHUB_SHA"]
    # The list endpoint can lag behind the processing acknowledgement.
    for attempt in range(5):
        if attempt:
            time.sleep(5)
        rows = analyses(os.environ["GITHUB_REPOSITORY"], upload)
        missing = verify(event, os.environ["GITHUB_REF"], sha, upload, rows)
        if not missing:
            break
        print("Waiting for " + ", ".join(sorted(missing)), flush=True)
    lines = [f"### CodeQL uploads for `{sha}`", ""]
    for category in categories(event).values():
        status = "missing" if category in missing else "verified"
        lines.append(f"- `{category}` {status}")
    summary = "\n".join(lines) + "\n"
    print(summary)
    with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as out:
        out.write(summary)
    if missing:
        sys.exit("Incomplete CodeQL batch")


if __name__ == "__main__":
    main()
