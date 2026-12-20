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
QUALITY = EXPERIMENT.with_name("vulkanstorm-quality.exe")
RECEIVER = EXPERIMENT.with_name("vulkanstorm-receiver.exe")
PHANTOM = EXPERIMENT.with_name("vulkanstorm-phantom.exe")
PROJECTOR = EXPERIMENT.with_name("vulkanstorm-projector.exe")
VIRTUAL = EXPERIMENT.with_name("vulkanstorm-virtual.exe")
REUSE = EXPERIMENT.with_name("vulkanstorm-reuse.exe")
MOTION = EXPERIMENT.with_name("vulkanstorm-motion.exe")
QUALITY_VIEWERS = (QUALITY, RECEIVER, PHANTOM, PROJECTOR, VIRTUAL, REUSE, MOTION)
CURRENT_POSE = b"Local shadow policy current pose, all casters, grouped by lamp"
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


def launch(exe, scratch, *, world=False, recording=None, avatar=False, legacy=False, stall_check=False,
           reject_lower_gl=False, records_check=False):
    if records_check:
        expected = {EXPERIMENT.parents[1]/stage/'RelWithDebInfo/vulkanstorm-m5-lod.exe'
                    for stage in ('M5Records','M5Validate','M5Material','M5Fresh','M5Media','M5Sun','M5SunParity','M5Appearance','M5SunLive','M5Fit','M5Texture','M5Transparent','M5Owned','M5Shared','M5Batches','M5Opaque')}
        if (world or recording is not None or avatar or legacy or stall_check or reject_lower_gl
                or exe not in expected or exe.resolve() != exe or scratch.parent != TEMP
                or not scratch.name.startswith('m5-record-probe-') or scratch.resolve()!=scratch
                or not scratch.is_dir() or any(scratch.iterdir())):
            raise ValueError('Record fixture requires the isolated viewer and a blank signed-out profile')
    if reject_lower_gl:
        expected = {EXPERIMENT.parents[1]/stage/'RelWithDebInfo/vulkanstorm-m5-lod.exe'
                    for stage in ('M5Cluster','M5Records','M5Validate','M5Material','M5Fresh','M5Media','M5Sun','M5SunParity','M5Appearance','M5SunLive','M5Fit','M5Texture','M5Transparent','M5Owned','M5Shared','M5Batches','M5Opaque')}
        if (world or recording is not None or avatar or legacy or stall_check or exe not in expected
                or exe.resolve() != exe or scratch.parent != TEMP or not scratch.name.startswith('m5-cap-')
                or scratch.resolve()!=scratch or not scratch.is_dir() or any(scratch.iterdir())):
            raise ValueError('Admission check requires a fresh signed-out profile and isolated M5 viewer')
    if stall_check:
        from m5_viewer import EXE
        if (world or recording is not None or avatar or legacy or exe != EXE or
                exe.name != "vulkanstorm-m5-lod.exe" or exe.resolve() != EXE or
                scratch.parent != TEMP or not scratch.name.startswith("m5-stall-") or
                scratch.resolve() != scratch or not scratch.is_dir() or any(scratch.iterdir())):
            raise ValueError("Stall check requires the isolated M5 LOD viewer and a fresh signed-out profile")
    if legacy and (world or recording or avatar):
        raise ValueError("Legacy control is for isolated ordinary prelogin only")
    env = os.environ.copy()
    env.pop("VKSTORM_TEST_RECORDS", None)
    if records_check:
        env["VKSTORM_TEST_RECORDS"] = "1"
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
    env.pop("VKSTORM_TEST_RIGGED_UPLOAD", None)
    if exe in (REUSE,MOTION) and not world and recording:
        env["VKSTORM_TEST_RIGGED_UPLOAD"] = "1"
    if recording and exe in (POSE,COMPLETE,*QUALITY_VIEWERS):
        env["VKSTORM_SCHEDULE"] = "1" if exe==POSE else "3" if exe in QUALITY_VIEWERS else "2"
    if exe == ROOM and recording:
        env["VKSTORM_GEOMETRY"] = "1"
    if avatar:
        if exe not in (AVATAR,ROOM,POSE,COMPLETE,*QUALITY_VIEWERS) or not recording:
            raise ValueError("Avatar replay requires the separate diagnostic executable and packet folder")
        env["VKSTORM_AVATAR_PROBE"] = "1"
        if exe in (ROOM,POSE,COMPLETE,*QUALITY_VIEWERS):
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
        args += ["--nonotifications", "--loginpage", "about:blank"]
        # Preserve the oracle invocation. This viewer's Windows tokenizer
        # removes the quotes required for the LLSD login URI setting.
        # Isolation uses blank profiles, AutoLogin FALSE and no login input.
        if exe == ORIGINAL:
            args += ["--loginuri", "http://127.0.0.1:1"]
        args += ["--set", "FirstRunThisInstall", "FALSE"]
        if legacy:
            args += ["--set", "RenderShadowMethod", "0"]  # LLShadowMethod::LEGACY
        if stall_check:
            args += ["--set", "YieldTime", "1050"]
        if reject_lower_gl:
            args += ["--set", "RenderMaxOpenGLVersion", "4.5"]
        startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = subprocess.SW_HIDE
    return subprocess.Popen([exe, *args], env=env, cwd=exe.parent, startupinfo=startup,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL), args


def ready(proc, seconds=100, *, scratch=None):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if proc.poll() is not None:
            raise RuntimeError(f"Viewer exited during startup ({proc.returncode})")
        if scratch is not None:
            login_ready(scratch)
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
    if b"OSMessageBox: We are sorry" in log or b" ERROR # " in log:
        raise RuntimeError("Isolated prelogin viewer reported a fatal error")
    return b"--> STATE_LOGIN_WAIT" in log


def finish_prelogin(proc, scratch, h):
    """Own only the scratch child launched here. Never close an attended login."""
    if proc.poll() is not None or b"STATE_LOGIN_WAIT -->" in login_log(scratch):
        return
    try:
        if login_ready(scratch):
            client.close(proc.pid, h or client.window(proc.pid))
            proc.wait(timeout=45)
    finally:
        if proc.poll() is None and b"STATE_LOGIN_WAIT -->" not in login_log(scratch):
            proc.terminate()
            proc.wait(timeout=10)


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


def run(candidate, count, label, disabled=False, burst=1, avatar=False, room=False, pose=False,
        complete=False, quality=False, *, receiver=False, phantom=False, projector=False, virtual=False,
        reuse=False, motion=False):
    if avatar and (not candidate or disabled):
        raise ValueError("Avatar startup requires the M1 observer")
    if quality and (not avatar or room or pose or complete):
        raise ValueError("Quality requires the dedicated exhaustive recorder")
    if receiver and not quality:
        raise ValueError("Receiver startup uses the quality checks")
    if phantom and not receiver:
        raise ValueError("Phantom startup uses the receiver checks")
    if projector and not phantom:
        raise ValueError("Projector startup uses the phantom checks")
    if virtual and not projector:
        raise ValueError("Virtual startup uses the projector checks")
    if reuse and not virtual:
        raise ValueError("Reuse startup uses the virtual checks")
    if motion and not reuse:
        raise ValueError("Motion startup uses the reuse checks")
    exe = (MOTION if motion else REUSE if reuse else VIRTUAL if virtual else
           PROJECTOR if projector else PHANTOM if phantom else
           RECEIVER if receiver else QUALITY if quality else
           COMPLETE if complete else POSE if pose else ROOM if room else AVATAR if avatar else
           EXPERIMENT if candidate else ORIGINAL)
    digest = file_hash(exe)
    if not candidate and digest != VIEWER:
        raise ValueError("Unexpected Firestorm executable")
    folder = OUT / label
    folder.mkdir(parents=True)
    identity = dict(binary_sha256=digest, product="Vulkanstorm" if candidate else "Firestorm",
                    stage="prelogin", surface="Windows.Graphics.Capture client RGB8, top left")
    if candidate:
        identity.update(world_vertex_sha256=world_vertex_digest())
        if quality:
            # Mark this batch before it can be mistaken for an earlier
            # complete-mode run. Verify the prior binaries and filter too.
            import schedule_capture
            pin = (schedule_capture.motion_build() if motion else schedule_capture.reuse_build() if reuse else
                   schedule_capture.virtual_build() if virtual else
                   schedule_capture.projector_build() if projector else
                   schedule_capture.phantom_build() if phantom else schedule_capture.receiver_build()
                   if receiver else schedule_capture.identity(quality=True))
            if pin["binary_sha256"] != digest or pin["world_vertex_sha256"] != identity["world_vertex_sha256"]:
                raise ValueError("Quality assets changed during startup")
            identity.update(capture="quality", **pin)
    else:
        identity.update(source=ORACLE, build=TAG, version=VERSION)
    # Quality qualification includes a separate ordinary launch with no
    # recorder environment. Keep its profile out of the cold/warm pair.
    for i in range(-1 if quality else 0,count):
        direct = i < 0
        scratch = folder / ("direct-private" if direct else "private")
        dest = folder / ("direct" if direct else str(i))
        dest.mkdir()
        record = dest / "packets" if candidate and not disabled and not direct else None
        start = time.monotonic()
        proc, args = launch(exe, scratch, recording=record, avatar=avatar and not direct)
        print(f"PID {proc.pid}, run {i}", flush=True)
        h = None
        try:
            ready(proc, scratch=scratch)
            deadline = time.monotonic() + 120
            while not login_ready(scratch):
                if time.monotonic() > deadline or proc.poll() is not None:
                    raise RuntimeError("Viewer failed to reach login")
                time.sleep(1)
            time.sleep(4)
            h = ready(proc, scratch=scratch)
            print("window", client.extent(proc.pid, h), flush=True)
            rows = observe(proc, h, dest, scratch, burst)
        finally:
            finish_prelogin(proc, scratch, h)
        if proc.returncode:
            raise RuntimeError(f"Exit code {proc.returncode}")
        result = dict(**identity, runs_before=max(0,i), args=args, frames=rows, **metrics(scratch),
                      elapsed_s=round(time.monotonic()-start, 3), exit=proc.returncode)
        if quality:
            log = login_log(scratch)
            result.update(recording=bool(record),current_pose=CURRENT_POSE in log)
            if receiver:
                result.update(receiver_enabled=b"Whole avatar shadow detail enabled" in log)
            if phantom:
                result.update(precision_enabled=b"Local shadow precision enabled" in log)
            if projector:
                result.update(projector_enabled=b"Wide projector pose completion enabled" in log)
            if virtual:
                result.update(virtual_enabled=b"Virtual shadow pages enabled, 512 interior" in log)
            if reuse:
                result.update(reuse_enabled=b"Avatar shadow reuse enabled, current pose, 1024 triangles per range" in log)
                result.update(upload_checked=b"Rigged upload and revision probe passed" in log and
                              b"Rigged upload and revision probe failed" not in log)
            if motion:
                result.update(motion_enabled=b"Fixed shadow motion validation enabled" in log)
                if direct:
                    result.update(upload_probe_absent=b"Rigged upload and revision probe" not in log)
            if direct:
                result.update(capture="direct")
        (dest / "observation.json").write_text(json.dumps(result, indent=2)+"\n")
        print("clean exit", metrics(scratch), flush=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--experiment", action="store_true")
    p.add_argument("--avatar", action="store_true")
    p.add_argument("--room", action="store_true")
    p.add_argument("--pose", action="store_true")
    p.add_argument("--complete", action="store_true")
    p.add_argument("--quality", action="store_true")
    p.add_argument("--disabled", action="store_true")
    p.add_argument("--runs", type=int, default=2)
    p.add_argument("--burst", type=int, choices=range(1, 13), default=1)
    a = p.parse_args()
    scheduler = sum((a.pose, a.complete, a.quality))
    if scheduler and (a.room or a.disabled or scheduler > 1):
        p.error("Select one scheduler and its dedicated recorder")
    run(a.experiment or a.avatar or a.room or bool(scheduler), a.runs, time.strftime("%Y%m%d-%H%M%S") +
        ("-quality-login" if a.quality else "-complete-login" if a.complete else "-pose-login" if a.pose else "-room-login" if a.room
         else "-avatar-login" if a.avatar else "-vs" if a.experiment else "-fs"),
        a.disabled, a.burst, a.avatar or bool(scheduler), a.room, a.pose, a.complete, a.quality)
