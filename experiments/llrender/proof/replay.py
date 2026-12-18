# SPDX-License-Identifier: GPL-3.0-or-later
"""M1 scene replay. No viewer or GPU. Output aggregate counts and hashes by default."""
import argparse
from dataclasses import dataclass
import hashlib
import json
import math
from pathlib import Path
import struct

ENABLED, HIDDEN, HUD, ATTACHED, RIGGED, AVATAR, IMPOSTOR, CONTROL = (1 << i for i in range(8))
UNKNOWN, LIGHT, PROJECTOR, ELIGIBLE, NO_POSE, INCOMPLETE = (1 << i for i in range(8, 14))


def require(ok, message):
    if not ok:
        raise ValueError(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


class Reader:
    def __init__(self, data):
        self.data, self.at = data, 0
        self.roundtrip = hashlib.sha256()

    def get(self, fmt):
        codec = struct.Struct("<"+fmt)
        require(self.at+codec.size <= len(self.data), "truncated packet")
        values = codec.unpack_from(self.data, self.at)
        for v in values:
            if isinstance(v, float):
                require(math.isfinite(v) and (v or math.copysign(1, v) > 0), "noncanonical number")
        self.at += codec.size
        self.roundtrip.update(codec.pack(*values))
        return values

    def count(self, stride):
        n, = self.get("I")
        require(n <= (len(self.data)-self.at)//stride, "invalid count")
        return range(n)


@dataclass(frozen=True)
class Item:
    key: tuple
    flags: int
    visible: int
    selected: int
    parent: tuple
    box: tuple
    emitter: tuple
    body: str
    faces: int
    joints: int
    uncertain: bool
    render_type: int = 0

    @property
    def casts(self):
        # A conservative candidate set. A visibility stamp has no authority here.
        return bool(self.flags & ENABLED and not self.flags & (HIDDEN | HUD))

    @property
    def point_caster(self):
        # M1SP v1 records the producer's draw-pool enum. SKY and WL_SKY
        # have no local geometry. Preserve contradictory records and all
        # unknown types conservatively, including control avatars.
        sky = self.render_type in (1,3) and not self.flags & (ATTACHED|RIGGED|AVATAR|CONTROL|LIGHT)
        return self.casts and not sky

    @property
    def lights(self):
        return bool(self.flags & ELIGIBLE)


@dataclass(frozen=True)
class Snapshot:
    tick: int
    world: bool
    size: tuple
    origin: tuple
    views: list
    ui: list
    items: dict
    digest: str


def decode(data, *, details=None):
    return parse(Reader(data),details=details)


def parse(r, *, details=None):
    data = r.data
    magic, version, tick, world, width, height, *origin = r.get("4s5I3d")
    require((magic, version) == (b"M1SP", 1), "unsupported scene version")
    require(world in (0, 1) and min(width, height, tick) > 0, "bad header")
    views = []
    for _ in r.count(76):
        view = r.get("2I16f")
        mask = tuple(r.get("I")[0] for _ in r.count(4))
        require(all(a < b for a, b in zip((0,)+mask, mask)), "unordered mask")
        views.append((view, mask))
    ui = [r.get("5i") for _ in r.count(20)]
    items = {}
    last = 0
    for _ in r.count(108):
        slot, generation, visible, selected = r.get("4I")
        require(slot > last and generation and visible < 2 and selected < 2, "invalid object key")
        last = slot
        start = r.at
        flags, render_type, _, parent, pgen = r.get("2Ii2I")
        require(flags < 1 << 14 and bool(parent) == bool(pgen), "bad policy or parent")
        require(not flags & (PROJECTOR | ELIGIBLE) or flags & LIGHT, "invalid emitter")
        bounds = r.get("6f")
        require(all(a <= b for a, b in zip(bounds, bounds[3:])), "bad bounds")
        trs = r.get("10f")
        light_box = ()
        light = ()
        if flags & LIGHT:
            light = r.get("8fI")
            radius = light[6]
            require(radius > 0 or not flags & ELIGIBLE, "invalid light radius")
            light_box = tuple(x + side * max(0, radius) for side in (-1, 1) for x in trs[:3])
        faces = r.count(96)
        surfaces = [] if details is not None else None
        uncertain = bool(flags & (INCOMPLETE | NO_POSE))
        for _ in faces:
            face = r.get("4Ii3I16f")
            if surfaces is not None:
                surfaces.append(face)
            require(face[5] <= 3 and face[6] <= 3, "invalid material")
            uncertain |= not face[5] or face[6] == 3
        joints = r.count(48)
        pose_start = r.at
        for _ in joints:
            r.get("ii10f")
        if details is not None:
            details[slot] = (trs,light,surfaces,sha(data[pose_start:r.at]))
        key = (slot, generation)
        items[slot] = Item(key, flags, visible, selected, (parent, pgen), bounds, light_box,
                           sha(data[start:r.at]), len(faces), len(joints), uncertain, render_type)
    require(world or (not items and not views), "world records in a startup frame")
    for item in items.values():
        parent, gen = item.parent
        if parent:
            require(parent in items and items[parent].key == (parent, gen)
                    and items[parent].flags & AVATAR, "dangling skeleton")
    require(r.at == len(data), "trailing bytes")
    digest = sha(data)
    require(digest == r.roundtrip.hexdigest(), "roundtrip mismatch")
    return Snapshot(tick, bool(world), (width, height), tuple(origin), views, ui, items, digest)


class History:
    """One transaction per *complete* packet. Keep tombstones across empty frames."""
    def __init__(self, *, point_shadows=False):
        self.point_shadows = point_shadows
        self.tick, self.origin = 0, None
        self.items, self.generation, self.version = {}, {}, {}

    def ticket(self, slot):
        return self.items[slot].key, self.version[slot]

    def accepts(self, ticket):
        (slot, _), _ = ticket
        return slot in self.items and ticket == self.ticket(slot)

    def publish(self, snap):
        require(snap.tick > self.tick, "out-of-order frame")
        new, old = snap.items, self.items
        for slot, entity in new.items():
            previous = self.generation.get(slot, 0)
            require(entity.key[1] > previous or
                    (entity.key[1] == previous and slot in old), "retired generation")
        reset = self.origin is not None and (snap.origin != self.origin or snap.tick != self.tick+1)
        slots = old.keys() | new.keys()
        changed = {s for s in slots if reset or s not in old or s not in new or
                   old[s].key != new[s].key or old[s].body != new[s].body or
                   new[s].uncertain or new[s].flags & UNKNOWN}
        # Joint changes dirty dependent attachments even when their own TRS is stationary.
        changed |= {s for s, e in new.items() if e.parent[0] in changed}
        events = []
        invalidate_all = reset
        for slot in sorted(changed):
            for direction, state, origin in (("old", old, self.origin), ("new", new, snap.origin)):
                e = state.get(slot)
                if not e:
                    continue
                if (e.point_caster if self.point_shadows else e.casts):
                    invalidate_all |= bool(e.flags & UNKNOWN)
                    events.append((direction, "caster", e.key, origin, e.box))
                if e.lights:
                    events.append((direction, "light", e.key, origin, e.emitter))
        self.version = {s: snap.tick if s in changed else self.version[s] for s in new}
        self.generation.update({s: e.key[1] for s, e in new.items()})
        self.tick, self.items, self.origin = snap.tick, new, snap.origin
        return invalidate_all, events


def replay(folder):
    paths = sorted(folder.glob("*.m1"), key=lambda p: int(p.stem))
    require(paths and not list(folder.glob("*.partial")), "missing or incomplete samples")
    history = History()
    for path in paths:
        snap = decode(path.read_bytes())
        require(snap.tick == int(path.stem), "sample number mismatch")
        reset, events = history.publish(snap)
        objects = list(snap.items.values())
        yield dict(tick=snap.tick, world=snap.world, size=snap.size, sha256=snap.digest,
                   views=len(snap.views), widgets=len(snap.ui), objects=len(objects),
                   avatars=sum(bool(x.flags & AVATAR) for x in objects),
                   impostors=sum(bool(x.flags & IMPOSTOR) for x in objects),
                   faces=sum(x.faces for x in objects), joints=sum(x.joints for x in objects),
                   lights=sum(bool(x.flags & LIGHT) for x in objects),
                   eligible=sum(x.lights for x in objects), nearby=sum(x.selected for x in objects),
                   unstamped_candidates=sum(x.casts and not x.visible for x in objects),
                   unknown_bounds=sum(bool(x.flags & UNKNOWN) for x in objects),
                   dirty=len(events), reset=reset,
                   journal_sha256=sha(json.dumps(events, separators=(",", ":")).encode()))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("folder", type=Path)
    p.add_argument("--out", type=Path)
    p.add_argument("--require-world", action="store_true")
    args = p.parse_args()
    rows = list(replay(args.folder))
    require(rows == list(replay(args.folder)), "nondeterministic replay")
    if args.require_world:
        real = [r for r in rows if r["world"] and min(r["objects"], r["views"], r["joints"], r["faces"])]
        require(len(real) >= 2, "insufficient populated world frames")
    if args.out:
        args.out.write_text(json.dumps(rows, indent=2)+"\n")
    for row in rows:
        print(row["tick"], row["sha256"][:12], *(f"{k}={row[k]}" for k in
            ("views", "widgets", "objects", "avatars", "joints", "lights", "dirty", "reset")))
