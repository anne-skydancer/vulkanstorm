# SPDX-License-Identifier: GPL-3.0-or-later
"""Observe an already signed-in viewer. No input, logout, settings or window changes."""
import argparse
import ctypes as c
from ctypes import wintypes as w
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import time

from observe import OUT, ORIGINAL, EXPERIMENT, VIEWER, VERSION, TAG, ORACLE, file_hash
import client


def executable(pid):
    k = c.WinDLL("kernel32", use_last_error=True)
    opened = client.fn(k, "OpenProcess", w.HANDLE, w.DWORD, w.BOOL, w.DWORD)
    query = client.fn(k, "QueryFullProcessImageNameW", w.BOOL, w.HANDLE, w.DWORD, w.LPWSTR, c.POINTER(w.DWORD))
    closed = client.fn(k, "CloseHandle", w.BOOL, w.HANDLE)
    p = client.check(opened(0x1000, False, pid))
    try:
        n = w.DWORD(32768)
        path = c.create_unicode_buffer(n.value)
        client.check(query(p, 0, path, c.byref(n)))
        return Path(path.value)
    finally:
        closed(p)


def record(pid, label, count, interval, burst=1, *, world_vertices=None):
    exe = executable(pid)
    digest = file_hash(exe)
    if exe.samefile(ORIGINAL) and digest == VIEWER:
        identity = dict(product="Firestorm", build=TAG, version=VERSION, source=ORACLE)
    elif exe.samefile(EXPERIMENT):
        identity = dict(product="Vulkanstorm")
        if world_vertices is not None:
            identity["world_vertex_sha256"] = world_vertices
    else:
        raise ValueError("Unexpected viewer")
    h = client.window(pid, 600*420)
    if not h:
        raise RuntimeError("No matching viewer client")
    dest = OUT / (time.strftime("%Y%m%d-%H%M%S") + "-" + identity["product"] + "-" + label)
    dest.mkdir(parents=True)
    print(dest, flush=True)
    rows = []
    for i in range(count):
        if i:
            time.sleep(interval)
        if not executable(pid).samefile(exe):
            raise RuntimeError("Process replaced")
        start = datetime.now(timezone.utc).isoformat()
        frames = client.series(pid, h, burst)
        finish = datetime.now(timezone.utc).isoformat()
        for frame, stamps in frames:
            name = f"client-{len(rows):03}.png"
            frame.save(dest / name)
            row = dict(file=name, size=frame.size, start=start, end=finish, **stamps,
                       rgb_sha256=hashlib.sha256(frame.tobytes()).hexdigest())
            rows.append(row)
            print(name, frame.size, row["rgb_sha256"][:12], flush=True)
        result = dict(**identity, binary_sha256=digest, stage="world-observation",
                      surface="Windows.Graphics.Capture client RGB8, top left",
                      label=label, frames=rows)
        (dest / "observation.json").write_text(json.dumps(result, indent=2)+"\n")
    return dest


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("pid", type=int)
    p.add_argument("label", choices=["arrival", "still", "moving", "lighting", "ui", "repeat"])
    p.add_argument("--count", type=int, default=3)
    p.add_argument("--interval", type=float, default=1)
    p.add_argument("--burst", type=int, choices=range(1, 13), default=1)
    a = p.parse_args()
    record(a.pid, a.label, a.count, a.interval, a.burst)
