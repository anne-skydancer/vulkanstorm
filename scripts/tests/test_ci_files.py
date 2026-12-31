# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""The CI files parse, and the composite actions are used as declared.

Every YAML file under .github and the CI JSON files parse; every run step of
a composite action (.github/actions/*/action.yml) names its shell, uses only
the keys composite steps support and only declared inputs; every workflow
step that uses a local action passes only inputs it declares. actionlint
checks the workflows themselves (ci-lint.yaml).

The build workflows skip the same CI and documentation files (a `paths` list of
`**` and `!` exclusions, with the build inputs under .github included again; the same
list per event), and ci-lint.yaml paths cover every excluded CI file; documentation
(DOC_ONLY_IGNORES) is skipped by the builds without being linted.
"""
import json
import pathlib
import re
import subprocess
import sys

import yaml

ROOT = pathlib.Path(__file__).resolve().parents[2]
STEP_KEYS = {"name", "id", "if", "run", "shell", "env", "uses", "with", "working-directory", "continue-on-error"}

# Manual entry points call the same jobs without triggering a second automatic build.
PLATFORMS = ("windows", "linux")
MANUAL_BUILDS = {f"build-{platform}.yaml" for platform in PLATFORMS}
FILTERED_EVENTS = ("pull_request", "push")
SHOWN = 10  # differences listed in full before they are summarised
# Build-skipped without being linted: documentation has nothing for ci-lint to check.
DOC_ONLY_IGNORES = {"doc/**", "**/*.md"}
# Files under an excluded directory that still start the viewer builds: they decide what the
# viewer is built with. They must come after the exclusion that would hide them, because the
# last pattern that matches a file decides.
BUILD_INPUTS_IN_CI = (".github/build-platforms.json", ".github/actions/viewer-build/**")


def raw_triggers(workflow):
    """The `on` value as written: a mapping, a name or a list (YAML reads a bare `on` as True)."""
    return workflow.get(True, workflow.get("on"))


def triggers_of(workflow):
    """The `on` mapping of a workflow; a name or a list becomes {event: None} (no filters)."""
    triggers = raw_triggers(workflow)
    if isinstance(triggers, dict):
        return triggers
    if isinstance(triggers, str):
        return {triggers: None}
    if isinstance(triggers, list):
        return {str(event): None for event in triggers}
    return {}


def brief(patterns):
    """Sorted patterns as comma-separated text, summarised beyond SHOWN entries."""
    items = sorted(patterns)
    if not items:
        return "none"
    if len(items) <= SHOWN:
        return ", ".join(items)
    return f"{', '.join(items[:SHOWN])} and {len(items) - SHOWN} more"


def pattern_list(value):
    """A path filter as a list of strings (YAML allows a single string)."""
    if value is None:
        return []
    return [value] if isinstance(value, str) else [str(item) for item in value]


def check_build_jobs(workflows):
    """Automatic checks can run concurrently. Each platform can also run alone."""
    errors = []
    viewer = workflows.get("build-viewer.yaml", {})
    if set(triggers_of(viewer)) != {"push", "pull_request", "workflow_call"}:
        errors.append("build-viewer.yaml: expected push, pull_request and workflow_call")
    watched = triggers_of(workflows.get("pr-readiness.yaml", {})).get("workflow_run") or {}
    if viewer.get("name") not in watched.get("workflows", []):
        errors.append("PR readiness must watch the automatic build")
    jobs = viewer.get("jobs", {})
    for platform in PLATFORMS:
        check = f"checks-{platform}"
        checks = jobs.get(check, {})
        build = jobs.get(platform, {})
        publish = jobs.get(f"publish-{platform}", {})
        actions = [step for step in checks.get("steps", []) if step.get("uses") == "./.github/actions/ci-checks"]
        if len(actions) != 1 or actions[0].get("with", {}).get("platform") != "${{ env.PLATFORM }}":
            errors.append(f"{check} must run the checks for its own platform")
        if checks.get("needs") or checks.get("env", {}).get("PLATFORM") != platform:
            errors.append(f"{check} must plan its own platform independently")
        if checks.get("if") != f"github.event_name != 'workflow_dispatch' || inputs.platform == '{platform}'":
            errors.append(f"{check} must run automatically and on its own manual dispatch")
        if build.get("name", platform) != platform or pattern_list(build.get("needs")) != [check]:
            errors.append(f"{platform} must keep its check name and depend only on {check}")
        if set(pattern_list(publish.get("needs"))) != {check, platform} or publish.get("env", {}).get("PLATFORM") != platform:
            errors.append(f"publish-{platform} must depend only on its own checks and build")
        name = f"build-{platform}.yaml"
        manual = workflows.get(name, {})
        caller = manual.get("jobs", {}).get("build", {})
        if (set(triggers_of(manual)) != {"workflow_dispatch"} or set(manual.get("jobs", {})) != {"build"}
                or caller.get("uses") != "./.github/workflows/build-viewer.yaml"
                or caller.get("with") != {"platform": platform, "publish": "${{ inputs.publish }}"}):
            errors.append(f"{name} must dispatch only the {platform} build and forward publish")
    return errors


def check_path_lists(documents):
    """The build workflows skip the same files per event; ci-lint lints every CI file they skip."""
    errors = []
    # An empty or scalar workflow is kept as {} so a build workflow like that fails the
    # trigger check instead of being skipped.
    workflows = {path.name: doc if isinstance(doc, dict) else {} for path, doc in documents.items()
                 if path.parent.name == "workflows"}
    errors.extend(check_build_jobs(workflows))
    # Keep one sequential scan with no early upload. Both job names are
    # consumed by PR readiness, and the analyze job ID is part of the baseline.
    codeql = workflows["codeql.yaml"]["jobs"]
    scan, verify = codeql["analyze"], codeql["verify"]
    steps = scan["steps"]
    actions = [step["uses"] for step in steps if step.get("uses", "").startswith("github/codeql-action/")]
    if (actions != [f"github/codeql-action/{action}@v4" for action in ("init", "analyze", "upload-sarif")]
            or "strategy" in scan or scan["name"] != "CodeQL scans and upload"
            or verify["name"] != "Verify CodeQL uploads" or verify["needs"] != "analyze"):
        errors.append("codeql.yaml: scan sequentially, then upload and verify")
    named = {step["id"]: step for step in steps if "id" in step}
    init = next(step for step in steps if step.get("uses") == "github/codeql-action/init@v4")
    if (init["with"]["languages"] != "actions,python,javascript-typescript,c-cpp"
            or "if" in init or "if" in named["scan"] or "if" in scan
            or named["scan"]["env"].get("NODE_OPTIONS") != "--require=./scripts/ci_codeql_progress.cjs"):
        errors.append("codeql.yaml: every event must include C/C++ and report activity")
    options = json.loads(named["scan"]["env"].get("CODEQL_ACTION_EXTRA_OPTIONS", "{}"))
    verbosity = "--verbosity=progress++"
    if options.get("database") != {
            "trace-command": [verbosity, "--extractor-option=cpp.log_verbosity=2"],
            "finalize": [verbosity], "run-queries": [verbosity], "interpret-results": [verbosity]}:
        errors.append("codeql.yaml: keep progress++ and chatty C++ extractor logs")
    if (named["scan"]["with"].get("upload") != "never"
            or named["upload"]["with"].get("sarif_file") != "${{ steps.scan.outputs.sarif-output }}"
            or named["upload"]["with"].get("wait-for-processing") is not True):
        errors.append("codeql.yaml: only the final batch may upload results")
    by_event = {event: {} for event in FILTERED_EVENTS}  # event -> {workflow: the paths list, in order}
    build_names = sorted(name for name in workflows
                         if name not in MANUAL_BUILDS and name.startswith("build-") and name.endswith((".yaml", ".yml")))
    if not build_names:
        errors.append("no .github/workflows/build-*.yaml or build-*.yml build workflows found")
    for name in build_names:
        shorthand = not isinstance(raw_triggers(workflows[name]), dict)
        triggers = triggers_of(workflows[name])
        if "pull_request" not in triggers:
            errors.append(f"{name}: no pull_request trigger")
        for event in FILTERED_EVENTS:
            if event not in triggers:
                continue  # an on-demand build workflow has no push trigger
            config = triggers[event]
            if config is None and shorthand:
                errors.append(f"{name}: {event} is a shorthand trigger; it must be a mapping to carry paths-ignore")
                continue
            if not isinstance(config, dict) or "paths" not in config:
                errors.append(f"{name}: {event} has no paths")
                continue
            if "paths-ignore" in config:
                errors.append(f"{name}: {event} has both paths and paths-ignore")
            ordered = pattern_list(config["paths"])
            positives = [pattern for pattern in ordered if not pattern.startswith("!")]
            if not positives or ordered[0].startswith("!"):
                errors.append(f"{name}: {event} paths must start with an including pattern (GitHub rejects only `!` patterns)")
            excluded_at = {pattern[1:]: index for index, pattern in enumerate(ordered) if pattern.startswith("!")}
            for kept in BUILD_INPUTS_IN_CI:
                if kept not in ordered:
                    errors.append(f"{name}: {event} paths lacks '{kept}', which must start the viewer builds")
                elif ".github/**" in excluded_at and ordered.index(kept) < excluded_at[".github/**"]:
                    errors.append(f"{name}: {event} paths lists '{kept}' before '!.github/**', which would exclude it again")
            by_event[event][name] = ordered
    if by_event["pull_request"].get("build-viewer.yaml") != by_event["push"].get("build-viewer.yaml"):
        errors.append("build-viewer.yaml: push and pull_request path filters differ")
    ignored = set()  # the excluded patterns, without their `!`
    for event, lists in by_event.items():
        if not lists:
            continue
        reference_name = next(iter(lists))
        reference = lists[reference_name]
        for name, patterns in lists.items():
            ignored |= {pattern[1:] for pattern in patterns if pattern.startswith("!")}
            if patterns != reference:  # the order counts: the last matching pattern decides
                errors.append(f"{name} {event}: paths differs from {reference_name} "
                              f"(only here: {brief(set(patterns) - set(reference))}; "
                              f"missing: {brief(set(reference) - set(patterns))}; or in another order)")
    lint_trigger = triggers_of(workflows.get("ci-lint.yaml", {})).get("pull_request")
    if not isinstance(lint_trigger, dict) or "paths" not in lint_trigger:
        errors.append("ci-lint.yaml: pull_request has no paths")
    else:
        lint = set(pattern_list(lint_trigger["paths"]))
        for pattern in sorted(ignored - DOC_ONLY_IGNORES - lint):
            errors.append(f"ci-lint.yaml: paths lacks '{pattern}', which the build workflows skip")
    return errors


def main():
    errors = []
    # No ignore pattern may hide a CI file (a build-* pattern once hid a build workflow).
    ci_files = [p.relative_to(ROOT).as_posix() for p in (ROOT / ".github").rglob("*") if p.is_file()]
    ci_files += [p.relative_to(ROOT).as_posix() for p in (ROOT / "scripts").glob("ci_*")]
    result = subprocess.run(["git", "-C", str(ROOT), "check-ignore", "--no-index", "--stdin", "-z"],
                            input="\0".join(ci_files).encode(), capture_output=True)
    hidden = [name for name in result.stdout.decode().split("\0") if name]
    errors += [f"{name}: matched by .gitignore" for name in hidden]
    documents = {}
    for path in sorted((ROOT / ".github").rglob("*.y*ml")):
        try:
            documents[path] = yaml.safe_load(path.read_text(encoding="utf-8"))
        except yaml.YAMLError as error:
            errors.append(f"{path.relative_to(ROOT)}: {error}")
    for name in (".github/build-platforms.json",):
        path = ROOT / name
        if path.exists():
            try:
                json.loads(path.read_text(encoding="utf-8"))
            except ValueError as error:
                errors.append(f"{name}: {error}")
    actions = {}
    for path in sorted((ROOT / ".github/actions").glob("*/action.yml")):
        action = documents.get(path) or {}
        rel = path.relative_to(ROOT)
        if action.get("runs", {}).get("using") != "composite":
            errors.append(f"{rel}: not a composite action")
            continue
        declared = set(action.get("inputs") or {})
        actions[f"./.github/actions/{path.parent.name}"] = declared
        for index, step in enumerate(action["runs"]["steps"]):
            if ("run" in step) == ("uses" in step):
                errors.append(f"{rel} step {index}: needs exactly one of run and uses")
            if "run" in step and "shell" not in step:
                errors.append(f"{rel} step {index}: a composite run step must name its shell")
            if set(step) - STEP_KEYS:
                errors.append(f"{rel} step {index}: unsupported keys {sorted(set(step) - STEP_KEYS)}")
        text = path.read_text(encoding="utf-8")
        if "matrix." in text:
            errors.append(f"{rel}: a composite action has no matrix context")
        for used in sorted(set(re.findall(r"inputs\.([A-Za-z0-9_]+)", text)) - declared):
            errors.append(f"{rel}: uses undeclared input {used}")
    for path, workflow in documents.items():
        if path.parent.name != "workflows" or not isinstance(workflow, dict):
            continue
        for job_name, job in (workflow.get("jobs") or {}).items():
            for step in job.get("steps") or []:
                uses = step.get("uses", "")
                if uses.startswith("./"):
                    if uses not in actions:
                        errors.append(f"{path.name} {job_name}: no local action {uses}")
                    elif set(step.get("with") or {}) - actions[uses]:
                        errors.append(f"{path.name} {job_name}: passes undeclared inputs "
                                      f"{sorted(set(step['with']) - actions[uses])} to {uses}")
    errors += check_path_lists(documents)
    names = {w.get("name") for p, w in documents.items() if p.parent.name == "workflows" and isinstance(w, dict)}
    for path, workflow in documents.items():
        if path.name == "pr-readiness.yaml":  # workflow_run names a workflow by its `name:`; a rename must not silence it
            watched = (raw_triggers(workflow).get("workflow_run") or {}).get("workflows", [])
            # The default branch also receives workflow_run events from canary.
            if not {"Vulkanstorm CodeQL", "CodeQL"}.issubset(watched):
                errors.append(f"{path.name}: watch both the current CodeQL workflow and canary's CodeQL")
            for wanted in watched:
                if wanted != "CodeQL" and wanted not in names:
                    errors.append(f"{path.name}: workflow_run watches '{wanted}', which no workflow is named")
            # a fork PR's pull_request* events have a read-only token: the job must skip them (the
            # workflow_run paths write for them), or the first write for another PR fails the run
            guard = " ".join(str((workflow.get("jobs") or {}).get("readiness", {}).get("if", "")).split())
            if "!startsWith(github.event_name, 'pull_request')" not in guard or                     "github.event.pull_request.head.repo.full_name == github.repository" not in guard:
                errors.append(f"{path.name}: the readiness job must skip every pull_request* event of a fork PR")
    if errors:
        sys.exit("\n".join(errors))
    print(f"{len(documents)} YAML file(s) parse; {len(actions)} composite action(s) consistent with their callers")


if __name__ == "__main__":
    main()
