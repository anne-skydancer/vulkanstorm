# SPDX-License-Identifier: GPL-3.0-or-later
"""One attended sign-in, followed by bounded, window-only observations. Never logs the viewer out."""
import argparse
import json
from pathlib import Path
import subprocess
import time

from observe import OUT, EXPERIMENT, REPO, file_hash, launch, login_log
from world import record, executable
from replay import replay

TOOLS = REPO / "build-vc180-m1/packages/bin"


def trace(pid, dest):
    # Only connect to a Tracy listener owned by the viewer we just launched.
    command = (f"Get-NetTCPConnection -State Listen -OwningProcess {int(pid)} "
               "| Where-Object { $_.LocalPort -ge 8086 -and $_.LocalPort -lt 8106 } "
               "| Select-Object -ExpandProperty LocalPort -Unique")
    try:
        ports = subprocess.check_output(["powershell.exe", "-NoProfile", "-Command", command],
                                        text=True, timeout=12, stderr=subprocess.DEVNULL,
                                        creationflags=subprocess.CREATE_NO_WINDOW).split()
        if len(ports) == 1 and 8086 <= int(ports[0]) < 8106:
            with (dest / "capture.log").open("wb") as stream:
                return subprocess.Popen([TOOLS / "tracy-capture.exe", "-a", "127.0.0.1",
                                         "-p", ports[0], "-s", "14", "-o", dest / "world.tracy"],
                                        stdout=stream, stderr=subprocess.STDOUT,
                                        creationflags=subprocess.CREATE_NO_WINDOW)
    except (OSError, ValueError, subprocess.SubprocessError):
        pass
    print("No unique application Tracy listener. Continuing without a trace.", flush=True)
    return None


def run(expected, seconds, profile, resume=None, burst=1, check_only=False):
    binary = file_hash(EXPERIMENT)
    if expected and expected.lower() != binary:
        raise ValueError("Unexpected staged viewer. Recheck the build before login.")
    if check_only:
        if not (REPO/".fixture-tmp/m01/capture.exe").is_file():
            raise RuntimeError("Run proof/windows.cmd to build the window observer")
        print("Ready", EXPERIMENT, binary, flush=True)
        return
    dest = OUT / (resume or time.strftime("%Y%m%d-%H%M%S-M1"))
    if dest.resolve().parent != OUT.resolve() or not dest.name.endswith("-M1"):
        raise ValueError("Expected a local M1 session")
    scratch, packets = dest/"private", dest/"packets"
    if resume:
        info = json.loads((dest/"session.json").read_text())
        pid = int(info["pid"])
        if info["binary_sha256"] != binary or not executable(pid).samefile(EXPERIMENT):
            raise RuntimeError("The original viewer is no longer available")
    else:
        dest.mkdir(parents=True)
        proc, args = launch(EXPERIMENT, scratch, world=True, recording=packets)
        pid = proc.pid
        (dest/"session.json").write_text(json.dumps(dict(binary_sha256=binary, pid=pid, args=args), indent=2))
    print(dest, "PID", pid, flush=True)
    end = time.monotonic() + seconds
    while b"--> STATE_STARTED" not in login_log(scratch):
        if (seconds and time.monotonic() > end) or not executable(pid).samefile(EXPERIMENT):
            raise RuntimeError("No world session observed. No world images recorded.")
        time.sleep(1)
    print("World started", flush=True)
    start = time.monotonic()
    task = None
    for delay, label in ((15, "arrival"), (45, "still"), (80, "repeat")):
        while time.monotonic() < start+delay:
            if not executable(pid).samefile(EXPERIMENT):
                raise RuntimeError("Viewer exited before the sample sequence completed")
            time.sleep(1)
        if profile and label == "arrival":
            task = trace(pid, dest)
        log = login_log(scratch)
        if b"STATE_STARTED -->" in log or b"Goodbye!" in log:
            break
        try:
            path = record(pid, label, 1 if burst > 1 else 3, 1, burst)
            (dest/f"{label}.txt").write_text(path.name)
        except (OSError, RuntimeError, subprocess.SubprocessError) as error:
            print("Observation missed", type(error).__name__, flush=True)
    if task:
        print("Tracy exit", task.wait(timeout=25), flush=True)
    rows = list(replay(packets))
    if rows != list(replay(packets)):
        raise RuntimeError("Replay diverged")
    (dest/"replay.json").write_text(json.dumps(rows, indent=2)+"\n")
    populated = [r for r in rows if r["world"] and min(r["objects"], r["views"], r["faces"], r["joints"])]
    if len(populated) < 2:
        raise RuntimeError("Insufficient populated scene samples")
    print("Replay succeeded.", len(populated), "populated world samples.", flush=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--expected-sha256")
    p.add_argument("--check-only", action="store_true", help="Check staging without starting the viewer")
    p.add_argument("--wait", type=int, default=1800, help="Seconds for manual sign-in. 0 follows the launched process")
    p.add_argument("--burst", type=int, choices=range(1, 13), default=1)
    p.add_argument("--resume", help="Existing session directory name to observe without relaunching")
    p.add_argument("--trace", action="store_true")
    args = p.parse_args()
    run(args.expected_sha256, args.wait, args.trace, args.resume, args.burst, args.check_only)
