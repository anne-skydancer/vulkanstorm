# SPDX-License-Identifier: GPL-3.0-or-later
"""Conservative CPU oracle for invalidating already resident point-shadow pages at any mip."""
from dataclasses import dataclass
import math

from replay import PROJECTOR, require


@dataclass(frozen=True)
class Page:
    light: tuple  # slot, generation
    face: int     # +X, -X, +Y, -Y, +Z, -Z
    dim: int      # number of pages across *this mip*
    x: int
    y: int


# Signed one-based coordinates for (horizontal, vertical, axial).
AXES = ((-3, -2, 1), (3, -2, -1), (1, 3, 2), (1, -3, -2), (1, -2, 3), (-1, -2, -3))
DEFAULT_USEFUL_TEXELS = 128


def overlaps(page, emitter, bounds, guard_texels=2, useful_texels=DEFAULT_USEFUL_TEXELS):
    require(0 <= page.face < 6 and 0 <= page.x < page.dim and 0 <= page.y < page.dim
            and guard_texels >= 0 and useful_texels > 0, "invalid page")
    center = [(a+b)*.5 for a, b in zip(emitter, emitter[3:])]
    radius = (emitter[3]-emitter[0])*.5
    lo = [a-b for a, b in zip(bounds, center)]
    hi = [a-b for a, b in zip(bounds[3:], center)]
    # Conservative expansion for f32 position/range error, including reconstructed center.
    eps = 2.e-6 * max(1., radius, *map(abs, bounds), *map(abs, emitter))
    if sum(max(0., a, -b)**2 for a, b in zip(lo, hi)) > (radius+eps)**2:
        return False

    def axis(k):
        j = abs(k)-1
        return (lo[j], hi[j]) if k > 0 else (-hi[j], -lo[j])

    u, v, (z0, z1) = map(axis, AXES[page.face])
    if z1 < -eps:
        return False
    # Reject only if the entire AABB is outside a side plane. No perspective divide.
    g = guard_texels / useful_texels
    for (a, b), index in ((u, page.x), (v, page.y)):
        lower = 2*(index-g)/page.dim-1
        upper = 2*(index+1+g)/page.dim-1
        if b < min(lower*z0, lower*z1)-eps or a > max(upper*z0, upper*z1)+eps:
            return False
    return True


def invalidated(snapshot, publication, resident, *, useful_texels=DEFAULT_USEFUL_TEXELS):
    reset, events = publication
    if reset:
        return set(resident)
    changed_lights = {key for _, kind, key, _, _ in events if kind == "light"}
    boxes = [box for _, kind, _, _, box in events if kind == "caster"]
    dirty = set()
    for page in resident:
        light = snapshot.items.get(page.light[0])
        if (not light or page.light != light.key or not light.lights or light.flags & PROJECTOR
                or page.light in changed_lights
                or any(overlaps(page, light.emitter, b, useful_texels=useful_texels) for b in boxes)):
            dirty.add(page)
    return dirty


class PageTable:
    """CPU admission model. Every issue supersedes older work, including after eviction."""
    def __init__(self, *, useful_texels=DEFAULT_USEFUL_TEXELS):
        require(useful_texels > 0, "invalid page width")
        self.useful_texels = useful_texels
        self.serial = 0
        self.pending = {}
        self.ready = set()

    def issue(self, page):
        self.serial += 1
        self.pending[page] = self.serial
        self.ready.discard(page)
        return page, self.serial

    def retire(self, page):
        self.pending.pop(page, None)
        self.ready.discard(page)

    def complete(self, ticket):
        page, serial = ticket
        if self.pending.get(page) != serial:
            return False
        del self.pending[page]
        self.ready.add(page)
        return True

    def advance(self, snapshot, publication):
        affected = invalidated(snapshot, publication, self.ready | self.pending.keys(),
                               useful_texels=self.useful_texels)
        for page in affected:
            self.retire(page)
        return affected
