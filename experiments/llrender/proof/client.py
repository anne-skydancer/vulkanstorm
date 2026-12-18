# SPDX-License-Identifier: GPL-3.0-or-later
"""PID-scoped Win32 client observations. Never read the desktop or window titles."""
import ctypes as c
from pathlib import Path
import struct
import subprocess
from ctypes import wintypes as w
from PIL import Image

u = c.WinDLL("user32", use_last_error=True)
u.SetProcessDpiAwarenessContext(c.c_void_p(-4))
visit = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)


def fn(library, name, result, *args):
    f = getattr(library, name)
    f.argtypes, f.restype = args, result
    return f


get_pid = fn(u, "GetWindowThreadProcessId", w.DWORD, w.HWND, c.POINTER(w.DWORD))
client = fn(u, "GetClientRect", w.BOOL, w.HWND, c.POINTER(w.RECT))
outer = fn(u, "GetWindowRect", w.BOOL, w.HWND, c.POINTER(w.RECT))
enum = fn(u, "EnumWindows", w.BOOL, visit, w.LPARAM)
size_window = fn(u, "SetWindowPos", w.BOOL, w.HWND, w.HWND, c.c_int, c.c_int,
                 c.c_int, c.c_int, w.UINT)
post = fn(u, "PostMessageW", w.BOOL, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
def check(ok):
    if not ok:
        raise c.WinError(c.get_last_error())
    return ok


def owner(hwnd):
    pid = w.DWORD()
    get_pid(hwnd, c.byref(pid))
    return pid.value


def window(pid, minimum=0):
    windows = []

    @visit
    def accept(h, _):
        r = w.RECT()
        if owner(h) == pid and client(h, c.byref(r)) and r.right*r.bottom >= minimum:
            windows.append((r.right*r.bottom, h))
        return True

    check(enum(accept, 0))
    return max(windows, default=(0, None))[1]


def extent(pid, h):
    if owner(h) != pid:
        raise RuntimeError("Viewer window closed")
    r = w.RECT()
    check(client(h, c.byref(r)))
    return r.right, r.bottom


def resize(pid, h, width, height):
    x, y = extent(pid, h)
    r = w.RECT()
    check(outer(h, c.byref(r)))
    check(size_window(h, None, 0, 0, r.right-r.left+width-x, r.bottom-r.top+height-y,
                      0x16))  # keep position, z-order, focus


def read(pid, h):
    return series(pid, h, 1)[0][0]


def series(pid, h, count):
    if not 1 <= count <= 12:
        raise ValueError("Expected 1 to 12 images")
    width, height = extent(pid, h)
    capture = Path(__file__).resolve().parents[3] / ".fixture-tmp/m01/capture.exe"
    data = subprocess.check_output([capture, str(pid), str(h), str(count)], timeout=15)
    stride = 16+width*height*4
    if len(data) != count*stride or extent(pid, h) != (width, height):
        raise RuntimeError("Client resized during capture")
    frames = []
    previous = None
    for pos in range(0, len(data), stride):
        source, received = struct.unpack_from("<qq", data, pos)
        if previous is not None and source <= previous:
            raise RuntimeError("Nonmonotonic compositor clock")
        previous = source
        frame = Image.frombytes("RGB", (width, height), data[pos+16:pos+stride], "raw", "BGRX")
        if frame.getcolors(128) is not None:
            raise RuntimeError("No usable viewer surface")
        frames.append((frame, dict(source_100ns=source, received_100ns=received)))
    return frames


def close(pid, h):
    if h and owner(h) == pid:
        check(post(h, 0x10, 0, 0))  # WM_CLOSE
