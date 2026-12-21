# SPDX-License-Identifier: GPL-3.0-or-later
"""Linux SDL2 hidden-window fixture for display admission and presentation.

Run python3 scripts/tests/sdl_renderer.py with SDL2 + desktop GL installed,
or pass --packages build-linux-x86_64/packages for the viewer's SDL build.
Use --require-device for a positive 4.6 run. A lower-version context exercises
the native fallback only. Does not override the driver version or launch a viewer.
"""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
RENDER = ROOT / "indra/llrender"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--packages", type=Path)
    parser.add_argument("--require-device", action="store_true")
    args = parser.parse_args()
    tmp = Path(os.environ.get("TMPDIR", ""))
    if tmp.name != ".fixture-tmp":
        tmp = ROOT / ".fixture-tmp"
    tmp.mkdir(exist_ok=True)
    env = dict(os.environ, TMPDIR=str(tmp))
    if args.packages:
        lib = args.packages.resolve() / "lib/release"
        sdl = ["-isystem", args.packages.resolve() / "include", "-L", lib,
               "-Wl,-rpath," + str(lib), "-lSDL2"]
    else:
        sdl = shlex.split(subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "sdl2"], text=True))
    window = (ROOT / "indra/llwindow/llwindowsdl2.cpp").read_text(encoding="utf-8-sig")
    device = (RENDER / "llgeometrydevice.cpp").read_text(encoding="utf-8-sig")
    manager = (RENDER / "llgl.cpp").read_text(encoding="utf-8-sig")
    with tempfile.TemporaryDirectory(dir=tmp, prefix="sdl-renderer-") as directory:
        work = Path(directory)
        # Use the actual SDL window negotiation and complete production owner
        # through display admission, resize, context validation and presentation.
        start = window.index("SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE")
        (work / "window.inc").write_text(window[start:window.index("// FIRE-32559:", start)] + "}\n")
        start = manager.index("#if LL_LINUX && LL_SDL2", manager.index("void LLGLManager::initExtensions()"))
        (work / "extensions.inc").write_text(manager[start:manager.index("#elif LL_LINUX", start)] + "#endif\n")
        start = device.index("namespace llgeometry\n{")
        (work / "owner.inc").write_text(device[start:device.index("bool submit(const Draw& draw,", start)] +
                                        "#endif\n}\n")
        exe = work / "sdl-renderer"
        subprocess.run([env.get("CXX", "g++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        "-O2", "-I", work, "-I", RENDER, Path(__file__).with_suffix(".cpp"),
                        *sdl, "-lGL", "-o", exe], cwd=work, env=env, check=True)
        subprocess.run([exe, *(["--require-device"] if args.require_device else [])],
                       cwd=work, env=env, check=True, timeout=30)
        subprocess.run([exe, "--compatibility"], cwd=work, env=env, check=True, timeout=30)


if __name__ == "__main__":
    main()
