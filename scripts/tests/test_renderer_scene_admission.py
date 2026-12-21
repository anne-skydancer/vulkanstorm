# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise cache and geometry budgets shared by all regions."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
VIEWER = ROOT / 'indra/newview'
TEMP = ROOT / '.fixture-tmp'

FIXTURE = r'''
#include "llsceneadmission.h"
#include <array>
#include <cassert>
#include <list>
#include <vector>

int main()
{
    using Budget = llscene::Admission;
    using namespace std::chrono;
    const auto start = Budget::Time{};
    const auto end = start + milliseconds(3);
    Budget combined(3, end);
    assert(combined.scanEnd(start) == start + milliseconds(1));
    assert(!combined.full(2) && combined.full(3));
    int calls = 0;
    for (int region = 0; region < 4; ++region)
    {
        for (int job = 0; job < 2; ++job)
        {
            if (combined.take(start)) ++calls;
        }
    }
    assert(calls == 3 && !combined.open(start));
    Budget expired(200, end);
    assert(expired.take(start));
    assert(!expired.take(end) && !expired.take(end + milliseconds(7)));
    Budget paused(0, end);
    assert(!paused.open(start) && !paused.take(start));
    for (int mode : {-2, -1})
    {
        Budget exempt(mode, end);
        for (int i = 0; i < 2048; ++i) assert(exempt.take(end));
    }
    unsigned int self = 0, neighbour = 0;
    for (unsigned int frame = 0; frame < 400; ++frame)
    {
        Budget tiny(1, end);
        const bool first = Budget::neighbourFirst(frame);
        if (tiny.take(start)) ++(first ? neighbour : self);
        assert(!tiny.take(start));
    }
    assert(self == 300 && neighbour == 100);

    // A blocked static object, new world content, a visible pose and
    // removal. The callback also enqueues new work during traversal.
    std::list<int> queue{1, 2, 3, 4};
    std::vector<int> seen;
    auto urgent = [](int v){ return v == 3 || v == 4; };
    int slots = 1;
    auto ready = [&]{ return slots-- > 0; };
    auto update = [&](int v)
    {
        seen.push_back(v);
        if (v == 1 && seen.size() == 1) queue.push_back(5);
        return v != 1;
    };
    llscene::deliver(queue, urgent, ready, update);
    assert((seen == std::vector<int>{1,3,4}));
    assert((queue == std::list<int>{2,5,1}));
    for (int i = 0; i < 2; ++i)
    {
        slots = 1;
        llscene::deliver(queue, urgent, ready, update);
    }
    assert((seen == std::vector<int>{1,3,4,2,5}));
    assert((queue == std::list<int>{1}));
}
'''


class Admission(unittest.TestCase):
    def test_contract(self):
        TEMP.mkdir(exist_ok=True)
        env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
        compiler = os.environ.get('CXX') or shutil.which('cl.exe') or shutil.which('g++') or 'clang++'
        with tempfile.TemporaryDirectory(dir=TEMP, prefix='Admission-') as name:
            work = Path(name)
            source = work / 'test.cpp'
            source.write_text(FIXTURE, encoding='utf-8')
            exe = work / 'test.exe'
            if Path(compiler).stem.lower() in ('cl', 'clang-cl'):
                args = ['/nologo', '/std:c++17', '/EHsc', '/W4', '/WX', '/I' + str(VIEWER), '/Fe:' + str(exe)]
            else:
                args = ['-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', VIEWER, '-o', exe]
            subprocess.run([compiler, *args, source], cwd=work, env=env, check=True, timeout=60)
            subprocess.run([exe], cwd=work, env=env, check=True, timeout=10)

    def test_viewer_wiring(self):
        source = (VIEWER / 'llviewerregion.cpp').read_text(encoding='utf-8')
        world = (VIEWER / 'llworld.cpp').read_text(encoding='utf-8')
        pipeline = (VIEWER / 'pipeline.cpp').read_text(encoding='utf-8')
        self.assertEqual(world.count('llscene::Admission admission('), 1)
        self.assertNotIn('S32 throttle = sNewObjectCreationThrottle', source)
        body = source.split('void LLViewerRegion::createVisibleObjects(')[1].split('\n}')[0]
        self.assertLess(body.index('admission.take()'), body.index('addNewObject(entry)'))
        self.assertIn('getCacheEntry(entry->getLocalID())', body)
        for function in ['prepareForRetirement', 'clearVOCacheFromMemory']:
            body = source.split('void LLViewerRegion::' + function + '()')[1].split('\n}')[0]
            for state in ['mVisibleEntries', 'mWaitingList', 'mVisibleGroups', 'mPendingParents']:
                self.assertIn(state + '.clear()', body)
        self.assertIn('children.upper_bound(mImpl->mChildAfter)', source)
        self.assertIn('llscene::deliver(mBuildQ1', pipeline)
        self.assertIn('LLShadowDirtyFeed::clearMeshLoaded(drawablep)', pipeline)


if __name__ == '__main__':
    unittest.main()
