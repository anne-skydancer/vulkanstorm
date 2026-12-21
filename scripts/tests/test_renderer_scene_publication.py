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

// Exercise the viewer's cull and draw-map decisions with two overlapping
// faces and a shadow pass between culling and the world distance update.
struct LLViewerCamera { enum { CAMERA_WORLD, CAMERA_SUN }; static inline int sCurCameraID = CAMERA_WORLD; };
struct LLViewerRegion { enum { PARTITION_VOLUME, PARTITION_PARTICLE }; };
struct LLSpatialGroup
{
    enum { ALPHA_DIRTY = 1, NEW_DRAWINFO = 2, GEOM_DIRTY = 4 };
    int mPartitionType = LLViewerRegion::PARTITION_VOLUME;
    int flags = 0, builds = 0, blended = 2;
    std::array<int, 2> depth{9, 3}, order{0, 1};
    LLSpatialGroup* getSpatialPartition() { return this; }
    bool hasState(int mask) const { return (flags & mask) != 0; }
    void setState(int mask) { flags |= mask; }
    void clearState(int mask) { flags &= ~mask; }
    void rebuildGeom()
    {
        ++builds;
        std::sort(order.begin(), order.end(), [&](int a, int b) { return depth[a] > depth[b]; });
        auto* group = this;
        const int alpha_count[] = {blended};
        // REBUILD_COMPLETION
    }
};
struct Queue
{
    int queued = 0;
    void markRebuild(LLSpatialGroup*) { ++queued; }
} gPipeline;

void angleChanged(LLSpatialGroup* group)
{
    const auto mPartitionType = group->mPartitionType;
    // CULL_DECISION
}

void draw(LLSpatialGroup* group, bool gCubeSnapshot = false, bool sShadowRender = false,
          bool sImpostorRender = false, bool sReflectionRender = false)
{
    // VIEW_DECISION
    // DRAW_DECISION
}

void checkAlpha()
{
    LLSpatialGroup group;
    angleChanged(&group);
    assert(gPipeline.queued == 0 && group.hasState(LLSpatialGroup::ALPHA_DIRTY));
    LLViewerCamera::sCurCameraID = LLViewerCamera::CAMERA_SUN;
    draw(&group);
    LLViewerCamera::sCurCameraID = LLViewerCamera::CAMERA_WORLD;
    draw(&group, true);
    draw(&group, false, true);
    draw(&group, false, false, true);
    draw(&group, false, false, false, true);
    assert(group.builds == 0 && group.order[0] == 0);
    // stateSort has now measured the faces from the other side.
    group.depth = {3, 9};
    draw(&group);
    draw(&group);
    assert(group.builds == 1 && group.order[0] == 1 && group.flags == 0);
    // A hidden volume has a pending angle change and an unrelated geometry
    // update. Publishing the latter must not acknowledge the former.
    angleChanged(&group);
    group.setState(LLSpatialGroup::GEOM_DIRTY);
    group.rebuildGeom();
    assert(group.flags == LLSpatialGroup::ALPHA_DIRTY && group.order[0] == 1);
    group.depth = {9, 3};
    draw(&group);
    assert(group.builds == 3 && group.order[0] == 0 && group.flags == 0);
    angleChanged(&group);
    group.blended = 0;
    group.rebuildGeom();
    assert(group.flags == 0);
    group.builds = 0;
    group.mPartitionType = LLViewerRegion::PARTITION_PARTICLE;
    angleChanged(&group);
    draw(&group);
    assert(group.builds == 0 && gPipeline.queued == 1);
    group.flags = LLSpatialGroup::NEW_DRAWINFO | LLSpatialGroup::GEOM_DIRTY;
    draw(&group, true);
    assert(group.builds == 0);
    draw(&group, false, true);
    assert(group.builds == 1);
}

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
    checkAlpha();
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
            # Compile the actual viewer decisions. The mock supplies the
            # queue and records the order when the batch builder runs.
            spatial = (VIEWER / 'llspatialpartition.cpp').read_text(encoding='utf-8')
            volume = (VIEWER / 'llvovolume.cpp').read_text(encoding='utf-8')
            rebuild = volume.split('void LLVolumeGeometryManager::rebuildGeom(')[1].split('\n}')[0]
            sort = (VIEWER / 'pipeline.cpp').read_text(encoding='utf-8').split('void LLPipeline::postSort(')[1]
            cull = spatial.index('group->setState(LLSpatialGroup::ALPHA_DIRTY);')
            view = sort.index('const bool sort_world_alpha')
            draw = sort.index('const bool refresh_alpha')
            end = sort.index('for (LLSpatialGroup::draw_map_t::iterator', draw)
            self.assertLess(end, sort.index('sCull->pushDrawInfo('))
            code = FIXTURE.replace('// CULL_DECISION', spatial[cull:spatial.index('\n                }', cull)])
            code = code.replace('// REBUILD_COMPLETION', rebuild[rebuild.rindex('group->clearState(LLSpatialGroup::GEOM_DIRTY);'):])
            code = code.replace('// VIEW_DECISION', sort[view:sort.index(';', view)+1])
            source.write_text(code.replace('// DRAW_DECISION', sort[draw:end]), encoding='utf-8')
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
