# SPDX-License-Identifier: GPL-3.0-or-later
"""Cross-language C++/Python packet and VSM dependency tests."""
import dataclasses
import math
from pathlib import Path
import subprocess
import sys
import tempfile

from replay import History, decode, replay, require
from residency import Page, PageTable, invalidated, overlaps
from recover import recover
from tilt import trace
from light_layouts import FACE, HEADER, summarise


def fails(f):
    try:
        f()
    except ValueError:
        return
    raise AssertionError("invalid input accepted")


def check_virtual_layouts():
    def frame(size=544, fov=1., aspect=2., narrow=512):
        return (b'M1LT\x01\0\0\0'+HEADER.pack(1,1.,2.,3.,2,2)
                +FACE.pack(1,0,narrow,1.,1.)+FACE.pack(2,0,size,fov,aspect)
                +FACE.pack(3,8,512,0.,1.)+FACE.pack(3,9,size,0.,1.))
    require(summarise(frame())['ratios']=={'point_1.0625':1}, 'fractional adjacent widths')
    require(summarise(frame(fov=2.,aspect=.5))['counts']['point_mixed']==1, 'vertical guard')
    for size in (0,513,543,545,1056,16384,32768,65536):
        fails(lambda: summarise(frame(size)))
    fails(lambda: summarise(frame(narrow=544)))
    fails(lambda: summarise(frame(aspect=1.)))


def check(folder):
    check_virtual_layouts()
    wire = (folder/"angles.bin").read_bytes()
    angles = list(trace(wire, (.25, -.5, .125)))
    faces = (folder/"layouts.bin").read_bytes()
    report = summarise(faces, angles)
    require(report['counts']['mixed_displays']==1 and report['ratios']=={'spot_2':1}
            and report['examples'][0]['display']==3 and report['counts']['point_submissions']==3,
            "same-display adjacency and opposing faces")
    require(summarise(faces[:-3], live=True)['counts']['displays']==4, "live snapshot")
    fails(lambda: summarise(faces[:-3], angles))
    fails(lambda: summarise(faces, angles[1:]))
    fails(lambda: summarise(faces+b'x', angles))
    require([a["pitch_down_deg"] for a in angles] == [0]+[53.1301]*4, "tilt axis")
    require([a["alpha_route"] for a in angles] == ["sorted", "fallback"]+["drew"]*3, "route lost")
    require([a["c1_status"] for a in angles] == ["unobserved", "rendered"]+["reused"]*3, "stale cascade")
    require([a["c1_ndc_x"] for a in angles] == [None]+[.25]*4 and
            angles[-1]["eye_step_m"] == 0 and angles[-1]["dt_ms"] == 15, "rebase / clock")
    require([a["same_camera"] for a in angles] == [None, None, False, True, True], "held view")
    require(all(a["cpu_interval_ms"] == 4 for a in angles), "display interval")
    _, slots, pool, reordered, moved = angles
    require((slots["slot0"], slots["target0"], slots["weight0"]) == (8, 9, .25), "slot handover")
    require(pool["spot_screen_members"] == reordered["spot_screen_members"] == moved["spot_screen_members"]
            and pool["spot_screen_order"] != reordered["spot_screen_order"] == moved["spot_screen_order"]
            and pool["spot_screen_params"] == reordered["spot_screen_params"] != moved["spot_screen_params"],
            "membership, order and light parameters")
    require(pool["point_placement"] == reordered["point_placement"] != moved["point_placement"]
            and pool["point_revisions"] != reordered["point_revisions"] == moved["point_revisions"],
            "tile relocation and redraw")
    fails(lambda: list(trace(wire[:12+668]+bytes(8)+wire[12+676:])))  # finish before start
    fails(lambda: list(trace(wire[:12+943]+b"\x01"+wire[12+944:])))  # tile outside pool
    fails(lambda: list(trace(wire[:-1])))
    fails(lambda: list(trace(wire+b"x")))
    rows = list(replay(folder))
    require(len(rows) == 10 and rows == list(replay(folder)), "replay")
    data = [(folder / f"{n}.m1").read_bytes() for n in range(1, 11)]
    for bad in (data[0][:20], data[0][:-1], data[0]+b"x", data[0][:4]+b"\2"+data[0][5:],
                data[0][:48]+b"\xff"*4+data[0][52:]):
        fails(lambda: decode(bad))
    frames = list(map(decode, data))
    # One joint in the first object. Mutating a float must not touch the parent index.
    original = data[0]
    marker = b"\1\0\0\0" + b"\xff"*4 + b"\0"*24
    require(original.count(marker) == 1, "joint marker")
    offset = original.index(marker)+8
    def replace(at, value):
        return original[:at]+value+original[at+4:]
    old = replace(offset, b"\0\0\0\x80")
    fails(lambda: decode(old))
    require(recover(old) == (original, 1) and recover(original) == (original, 0), "v1 recovery")
    fails(lambda: recover(replace(offset, b"\0\0\x80\x7f")))
    require(recover(replace(offset+12, b"\0\0\0\x80")) == (original, 1), "quaternion zero")
    parent = replace(offset-4, b"\0\0\0\x80")
    require(recover(parent) == (parent, 0), "integer field rewritten")
    fails(lambda: recover(replace(offset+12, b"\x01\0\xc0\x7f")))
    fails(lambda: recover(old[:-1]))
    history = History()
    history.publish(frames[0])
    ticket = history.ticket(2)
    # Change only the main-camera pitch, leaving emitters and caster state fixed.
    pitch_history = History()
    pitch_history.publish(frames[0])
    pitch_ticket = pitch_history.ticket(2)
    held = PageTable()
    pages = {Page((3, 1), face, dim, x, y) for face in range(6)
             for dim in (1, 2, 4) for x in range(dim) for y in range(dim)}
    for page in pages:
        require(held.complete(held.issue(page)), "initial fill")
    pending = held.issue(Page((3, 1), 0, 1, 0, 0))
    for tick, degrees in enumerate((12.58, 61.02, 31.52, 52.87, 31.97, 12.58, 12.58, 12.58), 2):
        angle = math.radians(degrees)
        c, s = math.cos(angle), math.sin(angle)
        v, mask = frames[0].views[0]
        changed = (v[:5]+(c,0,-s, 0,1,0, s,0,c)+v[14:], mask)
        moved = dataclasses.replace(frames[0], tick=tick, views=[changed, *frames[0].views[1:]])
        journal = pitch_history.publish(moved)
        require(journal == (False, []), "pitch invalidated fixed point scene")
        require(not held.advance(moved, journal), "view-only change retired a shadow page")
        require(pitch_history.accepts(pitch_ticket), "pitch discarded a valid work ticket")
    require(held.complete(pending) and held.ready == pages, "lost a cached or in-flight page")
    require(history.publish(frames[1]) == (False, []) and history.accepts(ticket), "view-only change")
    reset, events = history.publish(frames[2])
    dirty = invalidated(frames[2], (reset, events), pages)
    require(len(dirty) == 9 and all(p.face == 0 for p in dirty), "mip coverage")
    cache = PageTable()
    front, back = Page((3, 1), 0, 1, 0, 0), Page((3, 1), 1, 1, 0, 0)
    delayed = cache.issue(front)
    cached = cache.issue(back)
    require(cache.complete(cached) and not cache.complete(cached), "double completion")
    require(cache.advance(frames[2], (reset, events)) == {front}, "wrong pending page retired")
    fresh = cache.issue(front)
    require(not cache.complete(delayed) and cache.complete(fresh) and back in cache.ready,
            "caster changed while the light stayed fixed")
    evicted = cache.issue(back)
    cache.retire(back)
    replacement = cache.issue(back)
    require(not cache.complete(evicted) and cache.complete(replacement), "evicted ticket accepted")
    require(invalidated(frames[2], (True, []), pages) == pages, "unknown history")
    faces = [Page((3, 1), i, 1, 0, 0) for i in range(6)]
    emitter = frames[2].items[3].emitter
    for point, expected in (((0, 0, 0), set(range(6))), ((1, 1, -1), {0, 2, 5}),
                            ((2, 0, 2), {0, 4}), ((11, 0, 0), set()), ((-7, 0, 0), {1})):
        require({p.face for p in faces if overlaps(p, emitter, point*2)} == expected, "seam / radius")
    require(not reset and [(x[0], x[1], x[4][0]) for x in events] ==
            [("old", "caster", 5.), ("new", "caster", 9.)], "off-camera motion")
    require(not history.accepts(ticket), "late update")
    fails(lambda: history.publish(frames[1]))
    ticket = history.ticket(2)
    _, events = history.publish(frames[3])
    require(not history.accepts(ticket) and [x[2][0] for x in events] == [1, 1, 2, 2], "pose dependency")
    _, events = history.publish(frames[4])
    require(invalidated(frames[4], (False, events), pages) == pages, "light change")
    require(cache.advance(frames[4], (False, events)) == {front, back} and not cache.ready, "stale pages")
    require([e[4][0] for e in events if e[1] == "light"] == [-10., -12.]
            and sum(e[2][0] == 2 for e in events) == 2, "range + alpha invalidation")
    ticket = history.ticket(2)
    _, events = history.publish(frames[5])
    require(bool(invalidated(frames[5], (False, events), pages)), "delete old footprint")
    require(len(events) == 1 and events[0][:3] == ("old", "caster", (2, 1)), "tombstone")
    fails(lambda: history.publish(dataclasses.replace(frames[4], tick=7)))
    history.publish(frames[6])
    require(history.ticket(2)[0] == (2, 2) and not history.accepts(ticket), "generation reuse")
    reset, events = history.publish(frames[7])
    require(reset and len({e[3] for e in events}) == 2, "origin discontinuity")
    _, events = history.publish(frames[8])
    require(len(events) == 1 and events[0][:2] == ("old", "caster"), "hide")
    require(history.publish(frames[9])[0], "unknown bounds require conservative fallback")
    history = History()
    history.publish(frames[0])
    require(history.publish(frames[2])[0], "missing sample")
    print("M1 PASS: 10 samples, 1/2/4/8 jobs, byte replay, stale updates, paired VSM invalidations")
    print("first", rows[0]["sha256"], "last", rows[-1]["sha256"])


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(dir=Path(sys.argv[1]).resolve().parent) as tmp:
        subprocess.run([Path(sys.argv[1]).resolve()], cwd=tmp, check=True)
        check(Path(tmp))
