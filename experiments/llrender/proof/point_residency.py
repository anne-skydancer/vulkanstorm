# SPDX-License-Identifier: GPL-3.0-or-later
"""Single-lamp fine page residency for the native point shadow proof.

The six current 128² roots have separate storage and are the caller's
responsibility. A missing fine entry means use that fallback. A 1024² face
has 8 x 8 fine pages, numbered face * 64 + y * 8 + x.
"""
import math
import operator


PAGE_COUNT = 6 * 8 * 8


def _index(value):
    if isinstance(value, bool):
        raise ValueError("boolean index")
    return operator.index(value)


class Pool:
    """CPU reference, one ordered submission stream and one pending batch.

    update() returns a candidate for planning. Raster draw, order the writes
    before sampling, then call finish() for the actual lighting table. On any
    recording failure call finish(False) instead. The caller must fence even
    failed submissions that may have issued GPU work. A fence is needed for
    storage reuse, not to read the result in the same ordered command stream.
    All public maps are detached snapshots.
    """
    def __init__(self, capacity, budget):
        self.capacity = _index(capacity)
        self.budget = _index(budget)
        if self.capacity < 0 or self.budget < 0:
            raise ValueError("negative capacity or draw budget")
        self.submission = 0
        self._completed = 0
        self._last_use = [0] * self.capacity
        self._revision = None
        self._cache = {}  # valid contents, including temporarily invisible pages
        self._targets = set()
        self._pending = None

    @property
    def draw(self):
        return {} if self._pending is None else self._pending[1].copy()

    def update(self, scores, revision, completed):
        """Plan one display. completed is the inclusive safe submission index.

        revision is an immutable tuple covering the scene, lamp, materials and
        caster pose. Camera changes affect scores alone. A revision mismatch
        invalidates even cold pages, while outstanding fences still apply.
        """
        if self._pending is not None:
            raise RuntimeError("finish the current submission first")
        completed = _index(completed)
        if not self._completed <= completed <= self.submission:
            raise ValueError("invalid completion watermark")
        if not isinstance(revision, tuple):
            raise TypeError("expected an immutable revision tuple")
        hash(revision)
        priorities = {}
        for key, value in scores.items():
            page, score = _index(key), float(value)
            if not 0 <= page < PAGE_COUNT or not math.isfinite(score) or score < 0:
                raise ValueError("invalid fine page or priority")
            priorities[page] = score

        if self._revision != revision:
            self._revision = revision
            self._targets.clear()
            self._cache.clear()
        self._completed = completed
        self.submission += 1

        # A challenger must beat the previous choice by more than 1/8.
        # Keep the choice sticky even while waiting for a retired slot.
        def rank(page):
            old = page in self._targets
            return (-priorities[page] * (1 if old else 8/9), not old, page)

        order = sorted(priorities, key=rank)
        top = order[:self.capacity]
        self._targets = set(top)
        misses = [p for p in top if p not in self._cache][:self.budget]
        # Preserve spare resident hits when the draw budget binds. Withhold
        # only as many slots as can be filled this batch. Republishing a
        # displaced page every frame would keep its slot in flight forever.
        hits = [p for p in order if p in self._cache]
        keep = {p: self._cache[p] for p in hits[:self.capacity-len(misses)]}
        pinned = set(keep.values())
        owners = {slot: p for p, slot in self._cache.items()}
        available = [slot for slot, last in enumerate(self._last_use)
                     if slot not in pinned and last <= completed]
        # Empty slots first, then least recently used content. Stable physical
        # tie-breaking makes the plan independent of input dictionary order.
        available.sort(key=lambda slot: (slot in owners, self._last_use[slot], slot))
        draw = dict(zip(misses, available))
        for slot in draw.values():
            if slot in owners:
                # Even a failed batch may have overwritten the old depth.
                del self._cache[owners[slot]]
        self._pending = keep, draw
        return keep | draw

    def finish(self, success=True):
        """Publish current hits plus the entire draw batch only on success."""
        if self._pending is None:
            raise RuntimeError("no open submission")
        if type(success) is not bool:
            raise TypeError("expected a batch success flag")
        keep, draw = self._pending
        self._pending = None
        for slot in (*keep.values(), *draw.values()):
            self._last_use[slot] = self.submission
        if success:
            self._cache.update(draw)
            return keep | draw
        return keep.copy()


class Transitions:
    """Reserve withdrawing pages until their visibility reaches the root.

    Only same-revision depths can fade. A failed replacement gets no credit.
    Pass request() to Pool.update and its finish() result to publish().
    """
    def __init__(self, capacity, steps=4):
        self.capacity = _index(capacity)
        self.steps = _index(steps)
        if self.steps < 1 or self.capacity < 0:
            raise ValueError("invalid transition parameters")
        self.revision = None
        self.wanted = set()
        self.age = {}

    def request(self, scores, revision):
        if self.revision != revision:
            self.wanted.clear()
            self.age.clear()
            self.revision = revision

        def rank(k):
            return (-scores[k]*(1 if k in self.wanted else 8/9), k not in self.wanted, k)

        order = sorted(scores, key=rank)
        self.wanted = set(order[:self.capacity])
        # Even if the camera turns away, retain each nonzero survivor.
        hold = {k for k,a in self.age.items() if k in self.wanted or a>1}
        requests = {k:2. for k in hold}
        for k in order[:self.capacity]:
            if len(requests)==self.capacity:
                break
            requests.setdefault(k,1.+.5*scores[k]/max(1,scores[order[0]]))
        return requests

    def publish(self, cells):
        self.age = {k:min(self.steps,self.age.get(k,0)+(1 if k in self.wanted else -1))
                    for k in cells}
        if any(a<=0 for a in self.age.values()):
            raise RuntimeError("withdrawing an unpublished page")
        return {k:a/self.steps for k,a in self.age.items()}
