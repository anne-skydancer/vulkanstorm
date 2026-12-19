# SPDX-License-Identifier: GPL-3.0-or-later
"""Temporal controls for the native point shadow pool. No viewer or GPU."""
import random
import unittest

from point_residency import PAGE_COUNT, Pool, Transitions


REV = (1, 2, 3, 4)


class Residency(unittest.TestCase):
    def test_retirement_reversal_and_epoch(self):
        pool = Pool(1,1)
        fades = Transitions(pool.capacity)

        def display(k,revision=REV,success=True):
            scores = fades.request({k:100},revision)
            pool.update(scores,revision,pool.submission)
            return fades.publish(pool.finish(success))

        self.assertEqual(display(5,success=False),{})
        self.assertEqual([display(5)[5] for _ in range(4)],[.25,.5,.75,1])
        self.assertEqual(display(6),{5:.75})
        self.assertEqual(display(5),{5:1})
        self.assertEqual([display(6) for _ in range(4)],[{5:.75},{5:.5},{5:.25},{6:.25}])
        self.assertEqual(display(6,(99,),False),{})
        self.assertEqual(display(6,(99,)),{6:.25})

    def test_same_revision_changes_are_bounded(self):
        rng = random.Random(7731)
        pool = Pool(13,4)
        fades = Transitions(pool.capacity)
        last = {}
        for i in range(500):
            scores = {k:rng.randrange(1,100) for k in rng.sample(range(27),rng.randrange(28))}
            pool.update(fades.request(scores,REV),REV,max(0,i-3))
            current = fades.publish(pool.finish(i%11!=0))
            for k in last.keys()|current.keys():
                self.assertLessEqual(abs(last.get(k,0)-current.get(k,0)),.25)
            last = current

    def test_cold_fill_hold_and_revisit(self):
        pool = Pool(3, 2)
        scores = {383: 1, 64: 2, 0: 2}
        self.assertEqual(pool.update(scores, REV, 0), {0: 0, 64: 1})
        self.assertEqual(pool.draw, {0: 0, 64: 1})
        first = pool.finish()
        self.assertEqual(pool.submission, 1)
        pool.update(scores, REV, 0)
        self.assertEqual(pool.draw, {383: 2})
        full = pool.finish()
        self.assertEqual(first, {0: 0, 64: 1})
        self.assertEqual(full, {0: 0, 64: 1, 383: 2})
        for demand in (scores, {}, {383: 1}, scores):
            pool.update(demand, REV, 0)
            self.assertEqual(pool.draw, {})
            self.assertEqual(pool.finish(), {p: full[p] for p in demand})

    def test_hysteresis_control(self):
        pool = Pool(1, 1)
        winners = []
        draws = 0
        for frame in range(120):
            scores = {7: 100, 8: 99 if frame % 2 == 0 else 101}
            winners.append(max(scores, key=scores.get))
            pool.update(scores, REV, frame)
            draws += len(pool.draw)
            self.assertEqual(pool.finish(), {7: 0})
        self.assertEqual(sum(a != b for a, b in zip(winners, winners[1:])), 119)
        self.assertEqual(draws, 1)
        pool.update({7: 8, 8: 9}, REV, 120)
        self.assertFalse(pool.draw)
        pool.finish()
        pool.update({7: 8, 8: 10}, REV, 121)
        self.assertEqual(pool.draw, {8: 0})
        self.assertEqual(pool.finish(), {8: 0})

    def test_replacement_progress_when_readers_lag(self):
        pool = Pool(2, 1)
        for frame in range(2):
            pool.update({1: 2, 2: 1}, REV, 0)
            pool.finish()
        # Both pages are still requested. Page 2 must stop accumulating
        # readers so it can retire and make room for page 3.
        scores = {1: 2, 2: 1, 3: 4, 4: 0}
        for completed in (0, 1):
            pool.update(scores, REV, completed)
            self.assertFalse(pool.draw)
            self.assertEqual(pool.finish(), {1: 0})
        pool.update(scores, REV, 2)
        self.assertEqual(pool.draw, {3: 1})
        self.assertEqual(pool.finish(), {1: 0, 3: 1})

    def test_budget_preserves_spare_hits(self):
        pool = Pool(3, 1)
        for frame in range(3):
            pool.update({1: 1, 2: 1, 3: 1}, REV, frame)
            pool.finish()
        for frame in range(3, 6):
            pool.update({1: 1, 2: 1, 3: 1, 4: 9, 5: 9, 6: 9}, REV, frame)
            self.assertEqual(len(pool.draw), 1)
            result = pool.finish()
            self.assertEqual(len(result), 3)
        self.assertEqual(set(result), {4, 5, 6})

    def test_revision_and_copy_on_write(self):
        for channel in range(len(REV)):
            other = list(REV)
            other[channel] += 1
            pool = Pool(2, 2)
            pool.update({1: 1}, REV, 0)
            first = pool.finish()
            pool.update({1: 1}, tuple(other), 0)
            self.assertEqual(pool.draw, {1: 1})
            self.assertEqual(pool.finish(), {1: 1})
            self.assertEqual(first, {1: 0})
            # Returning to the original stamp must not resurrect old data.
            self.assertEqual(pool.update({1: 1}, REV, 0), {})
            self.assertEqual(pool.finish(), {})
            pool.update({1: 1}, REV, 1)
            self.assertEqual(pool.draw, {1: 0})
            pool.finish()

    def test_failure_retains_only_untouched_hits(self):
        pool = Pool(3, 3)
        pool.update({1: 1, 2: 1, 3: 1}, REV, 0)
        old = pool.finish()
        plan = pool.update({1: 1, 4: 1, 5: 1}, REV, 1)
        self.assertEqual(pool.draw, {4: 1, 5: 2})
        pool.draw.clear()
        plan.clear()
        self.assertEqual(pool.finish(False), {1: 0})
        self.assertEqual(old, {1: 0, 2: 1, 3: 2})
        # Neither the former nor attempted occupants of those slots survive.
        pool.update({1: 1, 2: 1, 4: 1}, REV, 1)
        self.assertEqual(pool.finish(), {1: 0})
        pool.update({1: 1, 2: 1, 4: 1}, REV, 2)
        self.assertEqual(pool.draw, {2: 1, 4: 2})
        self.assertEqual(pool.finish(), {1: 0, 2: 1, 4: 2})

    def test_roots_only(self):
        for pool in (Pool(0, 4), Pool(4, 0)):
            for frame in range(3):
                self.assertEqual(pool.update({1: 1}, REV, frame), {})
                self.assertFalse(pool.draw)
                self.assertEqual(pool.finish(), {})

    def test_invalid_requests_are_not_submissions(self):
        pool = Pool(1, 1)
        for scores in ({-1: 1}, {384: 1}, {0: -1}, {1: float('inf')},
                       {2: float('nan')}, {3.5: 1}):
            with self.assertRaises((ValueError, TypeError)):
                pool.update(scores, REV, 0)
        with self.assertRaises(ValueError):
            pool.update({}, REV, 1)
        with self.assertRaises(TypeError):
            pool.update({}, ([],), 0)
        self.assertEqual(pool.submission, 0)
        pool.update({}, REV, 0)
        with self.assertRaises(RuntimeError):
            pool.update({}, REV, 0)
        pool.finish()
        with self.assertRaises(RuntimeError):
            pool.finish()
        pool.update({}, REV, 1)
        pool.finish()
        with self.assertRaises(ValueError):
            pool.update({}, REV, 0)
        self.assertEqual(pool.submission, 2)

    def test_pressure_motion_and_failed_writes(self):
        # Independently simulate actual physical content and all unfinished
        # reads and writes, including a partial raster followed by failure.
        rng = random.Random(1737)
        for capacity, budget in ((1, 4), (7, 2), (24, 8)):
            a, b = Pool(capacity, budget), Pool(capacity, budget)
            contents = [None] * capacity
            last_use = [0] * capacity
            completed = 0
            for frame in range(1, 481):
                if rng.randrange(3):
                    completed = max(completed, frame - rng.randrange(1, 6))
                revision = (1, frame//61, frame//97, frame//17)
                start = (frame//3)*5
                scores = {(start+i) % PAGE_COUNT: rng.randrange(12)
                          for i in range(rng.randrange(5, 50))}
                plan = a.update(scores, revision, completed)
                self.assertEqual(b.update(dict(reversed(scores.items())), revision, completed), plan)
                self.assertEqual(a.draw, b.draw)
                self.assertLessEqual(len(a.draw), budget)
                self.assertTrue(plan.keys() <= scores.keys())
                self.assertEqual(len(plan), len(set(plan.values())))
                failed = bool(a.draw) and frame % 7 == 0
                for page, slot in a.draw.items():
                    self.assertTrue(0 <= slot < capacity)
                    self.assertLessEqual(last_use[slot], completed)
                    contents[slot] = None if failed else (revision, page)
                    last_use[slot] = frame
                expected = {p: s for p, s in plan.items() if not failed or p not in a.draw}
                self.assertEqual(a.finish(not failed), expected)
                self.assertEqual(b.finish(not failed), expected)
                for page, slot in expected.items():
                    self.assertEqual(contents[slot], (revision, page))
                    last_use[slot] = frame


if __name__ == '__main__':
    unittest.main()
