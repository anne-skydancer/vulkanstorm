# SPDX-License-Identifier: GPL-3.0-or-later
"""Reproduce the observed behavior at the pinned revision without running a viewer."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
GEMINI = ROOT / "work" / "teleport-redesign"
PIN = "92069b8d51010b6441818f9390fb641ab8267590"
SCRATCH = ROOT / ".fixture-tmp" / "m01" / "teleport-review"
CONTROLLER = "teleport/llteleportcontroller.cpp"
STOCK = "tests/llteleportcore_test.cpp"
CORE = "teleport/teleport_core.cpp"
INPUTS = (CORE, "teleport/teleport_core.h", "teleport/teleport_types.h",
          "teleport/teleport_coords.h", "teleport/teleport_retire.h",
          "teleport/teleport_handoff.h", STOCK, CONTROLLER,
          "teleport/llteleportcontroller.h", "llagent.cpp", "llattachmentsmgr.cpp",
          "llattachmentsmgr.h", "lloutfitcheck.h")
FLAGS = ["-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-I."]


def snapshot(work):
    """Read immutable blobs, independent of branch movements, edits and line endings."""
    hashes = {}
    repo = GEMINI if GEMINI.is_dir() else ROOT
    for name in INPUTS:
        data = subprocess.check_output(
            ["git", "--no-optional-locks", "--no-replace-objects", "-C", repo,
             "cat-file", "blob", f"{PIN}:indra/newview/{name}"], cwd=work)
        target = work / name
        target.parent.mkdir(exist_ok=True)
        target.write_bytes(data)
        hashes[name] = hashlib.sha256(data).hexdigest()
    return hashes


def gate_includes(work):
    # The line ranges belong to PIN. Leave the viewer's decisions intact, including
    # its actual callback chain, time limits and the pre-send part of the main tick.
    def take(name, first, last):
        lines = (work / name).read_text(encoding="utf-8-sig").splitlines()
        return f'#line {first} "{name}"\n' + "\n".join(lines[first-1:last]) + "\n"

    includes = {
        "limits.inc": take("lloutfitcheck.h", 27, 28),
        "held.inc": take("teleport/llteleportcontroller.h", 53, 56),
        "holding.inc": take("llattachmentsmgr.h", 158, 158),
        "gate.inc": (
            take("llattachmentsmgr.cpp", 1122, 1257)
            + take("llagent.cpp", 4765, 4773)
            + take(CONTROLLER, 208, 226)
            + take(CONTROLLER, 509, 527)
            + take(CONTROLLER, 1430, 1449)
            # Stop after mCore.tick(). Observe the result instead of running the UI.
            + "saw_tick = true; saw_terminal = tick.terminal.has_value();\n}\n"
        ),
    }
    for name, body in includes.items():
        (work / name).write_text(body, encoding="utf-8")


def main():
    SCRATCH.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(dir=SCRATCH, prefix=f"{PIN[:11]}-"))
    print(f"Replay directory: {work}", flush=True)
    os.environ.update(TEMP=str(work), TMP=str(work), TMPDIR=str(work), GIT_NO_LAZY_FETCH="1")
    hashes = snapshot(work)
    gate_includes(work)
    cxx = os.environ.get("CXX", "g++")
    compiler = subprocess.check_output([cxx, "--version"], cwd=work, text=True).splitlines()[0]
    outputs = {}
    for case, source in [("stock", work / STOCK), ("events", HERE / "events.cpp"),
                         ("gate", HERE / "gate.cpp")]:
        exe = work / (case + (".exe" if os.name == "nt" else ""))
        subprocess.run([cxx, *FLAGS, CORE, source, "-o", exe], cwd=work, check=True)
        result = subprocess.run([exe], cwd=work, text=True, capture_output=True)
        if result.stderr:
            (work / f"{case}.log").write_text(result.stderr, encoding="utf-8")
            if result.returncode:
                print(result.stderr, end="", flush=True)
        print(result.stdout, end="", flush=True)
        result.check_returncode()
        outputs[case] = result.stdout.splitlines()
    fixtures = {name: hashlib.sha256((HERE / name).read_bytes()).hexdigest()
                for name in ("gate.cpp", "events.cpp", "run.py")}
    report = {"revision": PIN, "inputs_sha256": hashes, "fixtures_sha256": fixtures, "compiler": compiler,
              "flags": FLAGS, "outputs": outputs, "known_failures_reproduced": True}
    (work / "evidence.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print("Stock checks passed. Both replays reproduced the known failures.")


if __name__ == "__main__":
    main()
