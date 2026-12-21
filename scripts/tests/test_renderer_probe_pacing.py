# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the viewer's reflection refresh gates and face progression in isolation."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
VIEWER = ROOT / 'indra/newview'
TEMP = ROOT / '.fixture-tmp'


def fixture():
    source = (VIEWER / 'llreflectionmapmanager.cpp').read_text(encoding='utf-8')
    header = (VIEWER / 'llreflectionmapmanager.h').read_text(encoding='utf-8')

    def between(start, end):
        begin = source.index(start)
        return source[begin:source.index(end, begin)]

    # Supply the selected probe directly. Compile the actual gates on both
    # sides of the viewer's distance sorting and independent realtime loop.
    continuation = between('    LLReflectionMap* oldestOccluded = nullptr;',
                           '    // update distance to camera for all probes').split('\n', 1)[1]
    realtime = between('    if (realtime && closestDynamic != nullptr)',
                       '    static LLCachedControl<F32> sUpdatePeriod')
    admission = between('    if (!did_update && oldestProbe != nullptr)', '    if (oldestOccluded)')
    advance = between('void LLReflectionMapManager::doProbeUpdate()', '\n}\n') + '\n}'
    cooldown = next(line for line in header.splitlines() if 'U32 mCompleteProbeFrameCooldown' in line)
    return r'''
#include <cassert>
using U32 = unsigned int;
using F32 = float;
#define llassert assert
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_DISPLAY
#define LL_PROFILE_ZONE_NAMED_CATEGORY_DISPLAY(...)
#define llformat(...) 0
#define LLColor4(...) 0
struct LLPipeline {
    enum { RENDER_DEBUG_PROBE_UPDATES };
    bool hasRenderDebugMask(int) { return false; }
} gPipeline;

struct LLReflectionMap {
    struct Debug { void setDebugText(int, int) {} };
    Debug* mViewerObject = nullptr;
    bool mComplete = false;
    int mCubeIndex = 0;
    F32 mLastUpdateTime = 0.f;
    U32 faces = 0, starts = 0;
    void autoAdjustOrigin() { ++starts; }
};

struct LLReflectionMapManager {
    U32 mUpdatingFace = 0, sUpdateCount = 0;
    LLReflectionMap* mUpdatingProbe = nullptr;
    bool mRadiancePass = false, mRealtimeRadiancePass = false;
    F32 gFrameTimeSeconds = 0.f;
''' + cooldown + r'''
    bool isRadiancePass() const { return mRadiancePass; }
    void updateNeighbors(LLReflectionMap*) {}
    void doProbeUpdate();
    void updateProbeFace(LLReflectionMap* probe, U32 face) {
        assert(face == probe->faces % 6);
        assert(isRadiancePass() == (probe->faces % 12 >= 6));
        ++probe->faces;
        probe->mLastUpdateTime = gFrameTimeSeconds;
    }
    void tick(F32 now, LLReflectionMap* oldestProbe, LLReflectionMap* closestDynamic = nullptr) {
        gFrameTimeSeconds = now;
        bool did_update = false;
        bool realtime = closestDynamic != nullptr;
''' + continuation + realtime + admission + '\n    }\n};\n' + advance + r'''

int main() {
    LLReflectionMapManager manager;
    LLReflectionMap complete, firstBake, dynamic;
    complete.mComplete = true;
    manager.tick(.999f, &complete);
    assert(!complete.starts && !complete.faces && !manager.sUpdateCount);

    // At exactly one second a complete probe may start. Retain the active
    // probe across idle ticks, alternating irradiance and radiance correctly.
    for (U32 tick = 0; tick <= 44; ++tick) {
        manager.tick(1.f + tick / 64.f, tick ? &firstBake : &complete, &dynamic);
        assert(complete.faces == 1 + tick / 4 && complete.starts == 1);
        assert(dynamic.faces == 6 * (tick + 1));
        assert(firstBake.faces == 0 && manager.sUpdateCount == 1);
    }
    assert(!manager.mUpdatingProbe && complete.mComplete);

    // A first bake starts even during cooldown, and finishes in twelve updates.
    for (U32 tick = 0; tick < 12; ++tick) {
        manager.tick(2.f + tick / 64.f, &firstBake);
        assert(firstBake.faces == tick + 1 && firstBake.starts == 1);
        assert(firstBake.mComplete == (tick == 11));
    }
    assert(!manager.mUpdatingProbe && manager.sUpdateCount == 2);

    const F32 last = firstBake.mLastUpdateTime;
    manager.tick(last + .999f, &firstBake);
    assert(firstBake.faces == 12);
    manager.tick(last + 1.f, &firstBake);
    assert(firstBake.faces == 13 && manager.sUpdateCount == 3);
}
'''


class ProbePacing(unittest.TestCase):
    def test_completed_and_new_probes(self):
        TEMP.mkdir(exist_ok=True)
        env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
        compiler = os.environ.get('CXX') or shutil.which('cl.exe') or shutil.which('g++') or 'clang++'
        with tempfile.TemporaryDirectory(dir=TEMP, prefix='probe-pacing-') as name:
            work = Path(name)
            source = work / 'pacing.cpp'
            source.write_text(fixture(), encoding='utf-8')
            exe = work / 'pacing.exe'
            if Path(compiler).stem.lower() in ('cl', 'clang-cl'):
                args = ['/nologo', '/std:c++17', '/EHsc', '/W4', '/WX', '/Fe:' + str(exe)]
            else:
                args = ['-std=c++17', '-Wall', '-Wextra', '-Werror', '-o', exe]
            subprocess.run([compiler, *args, source], cwd=work, env=env, check=True, timeout=60)
            subprocess.run([exe], cwd=work, env=env, check=True, timeout=10)


if __name__ == '__main__':
    unittest.main()
