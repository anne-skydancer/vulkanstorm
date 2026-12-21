# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise display publication, every dependent view order and delayed mesh isolation."""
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
#include "llscenepublication.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <memory>
#include <vector>

struct Mesh
{
    std::vector<std::shared_ptr<Mesh>>& pending;
    int& count;
    bool append;
    void rebuildMesh()
    {
        ++count;
        if (append)
        {
            for (int i = 0; i < 80; ++i)
                pending.emplace_back(new Mesh{pending, count, false});
        }
    }
};

int main()
{
    using Scene = llscene::Publication;
    Scene scene;
    int delivered = 0;
    const auto publish = [&] { ++delivered; };
    for (bool auxiliary : {true, false})
    {
        // Early exit (suppressed, hidden or failing acquisition).
        Scene::View skipped(scene, auxiliary);
    }
    {
        Scene::View tiled(scene, true);
        tiled.prepare(publish);
    }
    assert(scene.revision() == 0 && delivered == 0);
    std::array<int, 5> order{0,1,2,3,4};
    do
    {
        Scene::View outer(scene, false);
        const auto previous = scene.revision();
        outer.prepare([&]{
            Scene::View reentrant(scene, false);
            assert(scene.nested());
            reentrant.prepare(publish);
            outer.prepare(publish);
            assert(previous == scene.revision());
            publish();
        });
        outer.prepare(publish);
        assert(!scene.nested());
        for (int view : order)
        {
            Scene::View dependent(scene, view != 0);
            dependent.prepare(publish);
            assert(scene.revision() == previous+1);
            assert(static_cast<unsigned>(delivered) == scene.revision());
        }
    } while (std::next_permutation(order.begin(), order.end()));
    assert(delivered == 120);

    std::vector<std::shared_ptr<Mesh>> pending;
    int background = 0, visible = 0;
    pending.emplace_back(new Mesh{pending, background, false});
    auto checkpoint = pending.size();
    pending.emplace_back(new Mesh{pending, visible, true});
    llscene::finishMeshes(pending, checkpoint);
    assert(background == 0 && visible == 81 && pending.size() == checkpoint);
    llscene::finishMeshes(pending, 0);
    assert(background == 1 && visible == 81 && pending.empty());
}
'''


class ScenePublication(unittest.TestCase):
    def test_contract(self):
        TEMP.mkdir(exist_ok=True)
        env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
        compiler = os.environ.get('CXX') or shutil.which('cl.exe') or shutil.which('g++') or 'clang++'
        with tempfile.TemporaryDirectory(dir=TEMP, prefix='ScenePublication-') as name:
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

    def test_live_boundary(self):
        pipeline = (VIEWER / 'pipeline.cpp').read_text(encoding='utf-8')
        display = (VIEWER / 'llviewerdisplay.cpp').read_text(encoding='utf-8')
        prepare = pipeline.split('void LLPipeline::prepareScene(')[1].split('void LLPipeline::updateGeom(')[0]
        self.assertEqual(pipeline.count('gMeshRepo.notifyLoadedMeshes()'), 1)
        for calls, source in [
            (['gMeshRepo.notifyLoadedMeshes()', 'createObjects(', 'processPartitionQ()',
              'updateGeom(', 'updateGL()', 'group->rebuildGeom()', 'llscene::finishMeshes('], prepare),
            (['scene.prepare(', 'gTextureList.updateImages(', 'gPipeline.prepareScene(',
              'mHeroProbeManager.renderProbes()', 'gPipeline.generateSunShadow(',
              'gPipeline.stateSort('], display.split('if (skip_world_3d)')[1]),
        ]:
            positions = [source.index(call) for call in calls]
            self.assertEqual(positions, sorted(positions))
        sort = pipeline.split('void LLPipeline::postSort(')[1].split('\n}')[0]
        self.assertNotIn('mGroupQ1', sort)
        self.assertNotIn('gMeshRepo', sort)
        self.assertIn('llscene::finishMeshes(mMeshDirtyGroup, first_mesh)', sort)
        self.assertNotIn('mMeshDirtyGroup.clear()', sort)


if __name__ == '__main__':
    unittest.main()
