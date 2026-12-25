# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""An out-of-range object is scored again on the next pass (LLVOCacheEntry::calcSceneContribution).

The rear pass can use a distance of a few metres. An object beyond it scored 0 and was still stamped visible, so
every later pass, the front pass at full draw distance included, kept the 0 until the camera moved. The test
compiles the real function against a small stub class with g++.

    python3 scripts/tests/test_scene_contribution_rescore.py
    VKSTORM_TEST_ROOT=PATH python3 scripts/tests/test_scene_contribution_rescore.py   (another source tree)"""
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(os.environ.get('VKSTORM_TEST_ROOT') or Path(__file__).resolve().parents[2])
VOCACHE = (ROOT / 'indra/newview/llvocache.cpp').read_text(encoding='utf-8', errors='replace')

STUB = r'''
#include <cmath>
#include <cstdio>
typedef float F32;
typedef unsigned int U32;
struct LLScalar { F32 v; F32 getF32() const { return v; } };
struct LLVector4a // only the x axis is used
{
    F32 x = 0.f;
    void setSub(const LLVector4a& a, const LLVector4a& b) { x = a.x - b.x; }
    LLScalar getLength3() const { return { std::fabs(x) }; }
};
struct LLVOCacheEntry
{
    static F32 sNearRadius;
    U32 mVisible = 0, mFrame = 10;
    F32 mSceneContrib = 0.f;
    LLVector4a mPosition;
    U32 getVisible() const { return mVisible; }
    void setVisible() { mVisible = mFrame; }
    const LLVector4a& getPositionGroup() const { return mPosition; }
    F32 getBinRadius() const { return 4.f; }
    void calcSceneContribution(const LLVector4a& camera_origin, bool needs_update, U32 last_update, F32 max_dist);
};
F32 LLVOCacheEntry::sNearRadius = 1.f;
'''

MAIN = r'''
static F32 pass(LLVOCacheEntry& e, F32 max_dist)
{
    e.calcSceneContribution(LLVector4a(), false, 1, max_dist);
    ++e.mFrame;
    return e.mSceneContrib;
}
int main()
{
    LLVOCacheEntry rear, kept, far_away, near_by;
    rear.mPosition.x = kept.mPosition.x = far_away.mPosition.x = 50.f;
    near_by.mPosition.x = 0.5f;
    printf("%f ", pass(rear, 2.f));
    printf("%f ", pass(rear, 128.f));
    printf("%f ", pass(kept, 128.f));
    kept.mPosition.x = 20.f; // a recomputation would change the score
    printf("%f ", pass(kept, 128.f));
    printf("%f ", pass(far_away, 2.f));
    printf("%f ", pass(far_away, 2.f));
    printf("%f\n", pass(near_by, 2.f));
}
'''


def function():
    """The text of calcSceneContribution, to its closing brace at column 0."""
    start = VOCACHE.index('void LLVOCacheEntry::calcSceneContribution(')
    return VOCACHE[start:VOCACHE.index('\n}\n', start) + 3]


class SceneContributionRescore(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shutil.which('g++')
        if not compiler:
            if os.environ.get('CI'):
                raise AssertionError('g++ not found on CI')
            raise unittest.SkipTest('g++ not found; calcSceneContribution was not compiled or run')
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / 'rescore.cpp'
            program = Path(tmp) / 'rescore.exe'
            source.write_text(STUB + function() + MAIN, encoding='utf-8')
            subprocess.run([compiler, '-std=c++17', str(source), '-o', str(program)], check=True)
            out = subprocess.run([str(program)], check=True, capture_output=True, text=True).stdout
        cls.scores = [float(v) for v in out.split()]

    def test_out_of_range_in_a_short_pass_is_scored_again(self):
        self.assertEqual(self.scores[0], 0.0)
        self.assertGreater(self.scores[1], 0.0)

    def test_in_range_keeps_the_score_without_recomputing(self):
        self.assertGreater(self.scores[2], 0.0)
        self.assertEqual(self.scores[3], self.scores[2])

    def test_out_of_range_twice_stays_zero(self):
        self.assertEqual(self.scores[4:6], [0.0, 0.0])

    def test_near_object_is_forced_to_load(self):
        self.assertEqual(self.scores[6], 1000.0)


if __name__ == '__main__':
    unittest.main()
