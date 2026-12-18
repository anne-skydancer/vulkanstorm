# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the Windows viewers with isolated profiles. No credentials or scene control."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import time

import client
from distribution import VIEWER, VERSION, file_hash
from inventory import ORACLE, ROOT, TAG

REPO = ROOT.parents[1]
OUT = REPO / "reports" / "llrender" / "observations"
TEMP = REPO / ".fixture-tmp" / "m01"
ORIGINAL = TEMP / "fs" / "Firestorm-Releasex64.exe"
EXPERIMENT = REPO / "build-vc180-m1" / "newview" / "RelWithDebInfo" / "vulkanstorm-bin.exe"
AVATAR = EXPERIMENT.with_name("vulkanstorm-avatar-packed.exe")
ROOM = EXPERIMENT.with_name("vulkanstorm-room-stream.exe")
POSE = EXPERIMENT.with_name("vulkanstorm-pose.exe")
COMPLETE = EXPERIMENT.with_name("vulkanstorm-complete.exe")
WORLD_VERTICES = (
    "alphaV avatarEyesV bumpV diffuseNoColorV diffuseV emissiveV fullbrightShinyV fullbrightV "
    "impostorV materialV pbralphaV pbrglowV pbropaqueV pbrterrainV terrainV treeV"
).split()


def world_vertex_digest():
    """A shader-only update leaves the executable hash unchanged."""
    digest = hashlib.sha256()
    for stem in sorted(WORLD_VERTICES):
        path = Path("app_settings/shaders/class1/deferred") / (stem+".glsl")
        source = (REPO/"indra/newview"/path).read_bytes()
        if (EXPERIMENT.parent/path).read_bytes() != source:
            raise ValueError(f"Stale M1 shader asset {path}")
        digest.update(path.name.encode("ascii")+b"\0"+hashlib.sha256(source).digest())
    return digest.hexdigest()


def launch(exe, scratch, *, world=False, recording=None, avatar=False):
    env = os.environ.copy()
    for key in ("APPDATA", "LOCALAPPDATA", "TEMP"):
        location = scratch / key
        location.mkdir(exist_ok=True, parents=True)
        env[key] = str(location.resolve(strict=True))
    env["TMP"] = env["TEMP"]
    env.pop("VKSTORM_EXTRACT", None)
    env.pop("VKSTORM_AVATAR_PROBE", None)
    env.pop("VKSTORM_WHOLE", None)
    env.pop("VKSTORM_GEOMETRY", None)
    env.pop("VKSTORM_SCHEDULE", None)
    if exe in (POSE,COMPLETE):
        env["VKSTORM_SCHEDULE"] = "2" if exe==COMPLETE else "1"
    if exe == ROOM and recording:
        env["VKSTORM_GEOMETRY"] = "1"
    if avatar:
        if exe not in (AVATAR,ROOM,POSE,COMPLETE) or not recording:
            raise ValueError("Avatar replay requires the separate diagnostic executable and packet folder")
        env["VKSTORM_AVATAR_PROBE"] = "1"
        if exe in (ROOM,POSE,COMPLETE):
            env["VKSTORM_WHOLE"] = "1"
    if recording:
        recording.mkdir(parents=True)
        env["VKSTORM_EXTRACT"] = str(recording.resolve(strict=True))
    args = ["--multiple", "--skipupdatecheck", "--disablecrashlogger", "--novoice",
            "--noaudio", "--set", "AutoLogin", "FALSE", "--set", "WindowMaximized", "FALSE",
            "--set", "WindowWidth", "1280", "--set", "WindowHeight", "800",
            "--set", "RenderShaderCacheEnabled", "TRUE"]
    startup = subprocess.STARTUPINFO()
    if world:
        args += ["--set", "RememberUser", "FALSE", "--set", "FSRememberUsername", "FALSE",
                 "--set", "RememberPassword", "FALSE"]
    else:
        args += ["--nonotifications", "--loginpage", "about:blank",
                 "--loginuri", "http://127.0.0.1:1", "--set", "FirstRunThisInstall", "FALSE"]
        startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = subprocess.SW_HIDE
    return subprocess.Popen([exe, *args], env=env, cwd=exe.parent, startupinfo=startup,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL), args


def ready(proc, seconds=100):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if proc.poll() is not None:
            raise RuntimeError(f"Viewer exited during startup ({proc.returncode})")
        h = client.window(proc.pid, 600*420)
        if h:
            return h
        time.sleep(0.5)
    raise RuntimeError("No matching viewer window")


def login_log(scratch):
    for path in (scratch / "APPDATA").glob("*/logs/*.log"):
        if path.name.lower() not in ("firestorm.log", "vulkanstorm.log", "secondlife.log"):
            continue
        return path.read_bytes()
    return b""


def login_ready(scratch):
    log = login_log(scratch)
    if b"STATE_LOGIN_WAIT -->" in log:
        raise RuntimeError("Login started, leave this session with the owner")
    return b"--> STATE_LOGIN_WAIT" in log


def metrics(scratch):
    log = login_log(scratch)
    files = [p for d in (scratch / "LOCALAPPDATA").glob("*/**/shader_cache")
             for p in d.iterdir() if p.is_file()]
    return dict(goodbye=b"Goodbye!" in log, cache_metadata_read=b"Loading shader cache metadata" in log,
                cache_files=len(files), cache_bytes=sum(p.stat().st_size for p in files),
                failed_binary_loads=log.count(b"Failed to load cached binary for shader:"))


def observe(proc, h, dest, scratch, burst):
    rows = []
    for width, height in ((1280, 800), (1024, 768), (1280, 800)):
        if not login_ready(scratch):
            raise RuntimeError("Viewer left login")
        client.resize(proc.pid, h, width, height)
        time.sleep(3)
        for sample in range(1 if burst > 1 else 2):
            if not login_ready(scratch):
                raise RuntimeError("Viewer left login")
            for frame, stamps in client.series(proc.pid, h, burst):
                key = f"client-{len(rows)}.png"
                frame.save(dest / key)
                rows.append(dict(file=key, requested=[width, height], size=frame.size, **stamps,
                                 rgb_sha256=hashlib.sha256(frame.tobytes()).hexdigest()))
                print(key, frame.size, rows[-1]["rgb_sha256"][:12], flush=True)
            time.sleep(1)
    return rows


def run(candidate, count, label, disabled=False, burst=1, avatar=False, room=False, pose=False, complete=False):
    if avatar and (not candidate or disabled):
        raise ValueError("Avatar startup requires the M1 observer")
    exe = COMPLETE if complete else POSE if pose else ROOM if room else AVATAR if avatar else EXPERIMENT if candidate else ORIGINAL
    digest = file_hash(exe)
    if not candidate and digest != VIEWER:
        raise ValueError("Unexpected Firestorm executable")
    folder = OUT / label
    folder.mkdir(parents=True)
    identity = dict(binary_sha256=digest, product="Vulkanstorm" if candidate else "Firestorm",
                    stage="prelogin", surface="Windows.Graphics.Capture client RGB8, top left")
    if candidate:
        identity.update(world_vertex_sha256=world_vertex_digest())
    else:
        identity.update(source=ORACLE, build=TAG, version=VERSION)
    scratch = folder / "private"
    for i in range(count):
        dest = folder / str(i)
        dest.mkdir()
        record = dest / "packets" if candidate and not disabled else None
        start = time.monotonic()
        proc, args = launch(exe, scratch, recording=record, avatar=avatar)
        print(f"PID {proc.pid}, run {i}", flush=True)
        h = None
        try:
            ready(proc)
            deadline = time.monotonic() + 120
            while not login_ready(scratch):
                if time.monotonic() > deadline or proc.poll() is not None:
                    raise RuntimeError("Viewer failed to reach login")
                time.sleep(1)
            time.sleep(4)
            h = ready(proc)
            print("window", client.extent(proc.pid, h), flush=True)
            rows = observe(proc, h, dest, scratch, burst)
        finally:
            if proc.poll() is None and login_ready(scratch):
                client.close(proc.pid, h or client.window(proc.pid))
                proc.wait(timeout=180)
        if proc.returncode:
            raise RuntimeError(f"Exit code {proc.returncode}")
        result = dict(**identity, runs_before=i, args=args, frames=rows, **metrics(scratch),
                      elapsed_s=round(time.monotonic()-start, 3), exit=proc.returncode)
        (dest / "observation.json").write_text(json.dumps(result, indent=2)+"\n")
        print("clean exit", metrics(scratch), flush=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--experiment", action="store_true")
    p.add_argument("--avatar", action="store_true")
    p.add_argument("--room", action="store_true")
    p.add_argument("--pose", action="store_true")
    p.add_argument("--complete", action="store_true")
    p.add_argument("--disabled", action="store_true")
    p.add_argument("--runs", type=int, default=2)
    p.add_argument("--burst", type=int, choices=range(1, 13), default=1)
    a = p.parse_args()
    if (a.pose or a.complete) and (a.room or a.disabled or (a.pose and a.complete)):
        p.error("Select one scheduler and its dedicated recorder")
    run(a.experiment or a.avatar or a.room or a.pose or a.complete, a.runs, time.strftime("%Y%m%d-%H%M%S") +
        ("-complete-login" if a.complete else "-pose-login" if a.pose else "-room-login" if a.room
         else "-avatar-login" if a.avatar else "-vs" if a.experiment else "-fs"),
        a.disabled, a.burst, a.avatar or a.pose or a.complete, a.room, a.pose, a.complete)
