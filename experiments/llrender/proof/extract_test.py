# SPDX-License-Identifier: GPL-3.0-or-later
"""Cross-language C++/Python packet and VSM dependency tests."""
import dataclasses
from pathlib import Path
import subprocess
import sys
import tempfile

from replay import History, decode, replay, require
from residency import Page, PageTable, invalidated, overlaps


def fails(f):
    try:
        f()
    except ValueError:
        return
    raise AssertionError("invalid input accepted")


def check(folder):
    rows = list(replay(folder))
    require(len(rows) == 10 and rows == list(replay(folder)), "replay")
    data = [(folder / f"{n}.m1").read_bytes() for n in range(1, 11)]
    for bad in (data[0][:20], data[0][:-1], data[0]+b"x", data[0][:4]+b"\2"+data[0][5:],
                data[0][:48]+b"\xff"*4+data[0][52:]):
        fails(lambda: decode(bad))
    frames = list(map(decode, data))
    history = History()
    history.publish(frames[0])
    ticket = history.ticket(2)
    require(history.publish(frames[1]) == (False, []) and history.accepts(ticket), "view-only change")
    reset, events = history.publish(frames[2])
    pages = {Page((3, 1), face, dim, x, y) for face in range(6)
             for dim in (1, 2, 4) for x in range(dim) for y in range(dim)}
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
