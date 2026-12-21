# SPDX-License-Identifier: GPL-3.0-or-later
"""Check bridge ownership and both spotlight receiver transforms independently of a viewer."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
VIEWER = ROOT / 'indra/newview'
TEMP = ROOT / '.fixture-tmp'


BRIDGE = r'''
#include "llshadowbridge.h"
#include <cassert>
#include <iostream>

namespace
{
template<class T> struct Ref
{
    T* value = nullptr;
    T* get() const { return value; }
};
struct Drawable;
struct Object
{
    Ref<Drawable> mDrawable;
    bool dead=false;
    bool isDead() const { return dead; }
};
struct Group
{
    Drawable* current = nullptr;
    Group* getSpatialPartition() { return this; }
    Drawable* asBridge() { return current; }
};
struct Drawable
{
    bool proxy=false, dead=false, root=true, active=false;
    Ref<Object> object;
    Drawable* mDrawable=nullptr;
    Drawable* bridge=nullptr;
    Group* group=nullptr;
    bool isSpatialBridge() const { return proxy; }
    bool isDead() const { return dead; }
    bool isRoot() const { return root; }
    Ref<Object> getVObj() const { return object; }
    Drawable* getSpatialBridge() const { return bridge; }
    Group* getSpatialGroup() const { return group; }
};
}

int main()
{
    using namespace llprojectorpool;
    using namespace llshadowbridge;
    Drawable owner,bridge,child;
    Object object{{&owner}},other;
    Group group{&bridge};
    bridge.proxy=true;
    bridge.mDrawable=&owner;
    owner.bridge=&bridge;
    owner.object.value=&object;
    owner.group=&group;
    owner.active=true;
    auto resolve=[&] { return activityOwner(&bridge,&object,&object); };
    assert(resolve()==&owner && activityOwner(&child,&other,&object)==&child);
    assert(!activityOwner(&bridge,&object,&other));
    for (bool* dead : {&object.dead,&owner.dead,&bridge.dead})
    {
        *dead=true;
        assert(!resolve());
        *dead=false;
    }
    owner.root=false; assert(!resolve()); owner.root=true;
    owner.object.value=&other; assert(!resolve()); owner.object.value=&object;
    owner.group=nullptr; assert(!resolve()); owner.group=&group;
    group.current=nullptr; assert(!resolve()); group.current=&bridge;
    bridge.mDrawable=&child; assert(!resolve()); bridge.mDrawable=&owner;
    owner.bridge=nullptr; assert(!resolve()); owner.bridge=&bridge;
    object.mDrawable.value=nullptr; assert(!resolve()); object.mDrawable.value=&owner;
    for (ObjectFlags flags : {ObjectFlags{false,true},ObjectFlags{true,false}})
    {
        bool prior=false, old=false;
        unsigned pushed=0, oldPushed=0;
        for (int i=0; i<128; ++i)
        {
            auto* source=i%2 ? &bridge : &owner;
            auto* root=activityOwner(source,&object,&object);
            assert(root==&owner);
            pushed+=!skip(flags,flags,root->active,false,prior);
            oldPushed+=!skip(flags,flags,source->active,false,old);
        }
        assert(pushed==1 && oldPushed==128 && prior);
        assert(!skip(flags,flags,true,true,prior)); // active fixture
        assert(!skip(flags,flags,false,false,prior) && !prior); // re-entry
        assert(!skip(flags,flags,false,false,prior)); // stationary mover edited
        assert(!skip(flags,flags,true,false,prior) && prior); // real reactivation
        assert(skip(flags,flags,true,false,prior));
        assert(layerTransition({},flags)); // server transition remains independent
    }
    // Ordinary drawables must retain the old rule for all flag combinations.
    for (unsigned i=0;i<128;++i)
    {
        const ObjectFlags obj{bool(i&1),bool(i&2)}, root{bool(i&4),bool(i&8)};
        const bool active=i&16, fixture=i&32;
        bool history=i&64;
        const bool change=(i&15) && active!=history;
        const bool expected=!change && hookSkips(obj,root,active,fixture);
        const bool expectedHistory=change ? active : history;
        assert(skip(obj,root,active,fixture,history)==expected && history==expectedHistory);
    }
    std::cout << "Root and bridge events 128 -> 1 push. Fixtures, detached bridges, transitions and 128 ordinary states passed\n";
}
'''

SPOT = r'''
#include "llshadowview.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <iostream>

int main()
{
    using namespace glm;
    const auto turn = rotate(mat4(1), -.73f, normalize(vec3(3,5,-2)));
    const auto mirror = scale(turn, vec3(-1,1,1));
    const auto axes = rotate(mat4(1), 1.17f, normalize(vec3(1,-2,3)));
    const mat4 bias(.5f,0.f,0.f,0.f, 0.f,.5f,0.f,0.f, 0.f,0.f,.5f,0.f, .5f,.5f,.5f,1.f);
    unsigned rays = 0;
    double maxError = 0, oldError = 0;
    for (float altitude : {0.f,3576.234f,4095.875f})
    for (const mat4& basis : {mat4(1),turn,mirror})
    for (const mat4& lampAxes : {mat4(1),axes})
    for (const vec3& shift : {vec3(0),vec3(-256,512,0)})
    for (float fov : {1.1f, 2.85f})
    for (bool offset : {false,true})
    {
        const auto eye = vec3(130.125f,89.625f,altitude) + shift;
        auto camera = translate(basis,-eye);
        if (offset) camera[3].z = std::nextafter(camera[3].z, camera[3].z + 1.f);
        const auto lamp = translate(mat4(1),eye + vec3(2.375f,-1.25f,3.75f)) * lampAxes;
        const auto proj = perspective(fov,1.3f,.21f,19.f);
        const auto legacy = llshadowview::forTile(camera,lamp,&proj,false);
        const auto split = llshadowview::forTile(camera,lamp,&proj,true);
        const auto old = bias * proj * inverse(lamp) * inverse(camera);
        assert(old == legacy.fromEye && vec3(camera * lamp[3]) == legacy.originEye);
        const auto lampEye = dmat4(camera) * dmat4(lamp);
        assert(length(dvec3(split.originEye) - dvec3(lampEye[3])) < 1.e-6);
        for (float distance : {1.f,4.f,10.f})
        for (float x : {-.5f,0.f,.5f})
        for (float y : {-.5f,0.f,.5f})
        {
            const dvec4 p(distance*x,distance*y,-distance,1.);
            const auto eyeSpace = vec4(lampEye * p);
            const auto exact = dmat4(bias) * dmat4(proj) * p;
            const auto error = [&](const mat4& map) {
                const auto clip = map * eyeSpace;
                return length(dvec3(clip)/double(clip.w) - dvec3(exact)/exact.w);
            };
            maxError = std::max(maxError,error(split.fromEye));
            oldError = std::max(oldError,error(legacy.fromEye));
            ++rays;
        }
    }
    assert(maxError < 4.e-6 && oldError > 1.e-4);
    std::cout << rays << " spotlight rays, max normalized error " << maxError
              << ", fallback " << oldError << '\n';
}
'''


def run_fixture(code, glm=None):
    TEMP.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
    compiler = os.environ.get('CXX') or shutil.which('cl.exe') or shutil.which('g++') or 'clang++'
    with tempfile.TemporaryDirectory(dir=TEMP, prefix='shadow-lookup-') as name:
        work = Path(name)
        source = work / 'lookup.cpp'
        source.write_text(code, encoding='utf-8')
        exe = work / 'lookup.exe'
        if Path(compiler).stem.lower() in ('cl', 'clang-cl'):
            args = ['/nologo', '/std:c++17', '/EHsc', '/W4', '/WX', '/I' + str(VIEWER), '/Fe:' + str(exe)]
            if glm:
                args += ['/external:I' + str(glm), '/external:W0']
        else:
            args = ['-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', VIEWER, '-o', exe]
            if glm:
                args += ['-isystem', glm]
        subprocess.run([compiler, *args, source], cwd=work, env=env, check=True, timeout=90)
        subprocess.run([exe], cwd=work, env=env, check=True, timeout=15)


class ShadowLookup(unittest.TestCase):
    def test_activity_owner(self):
        run_fixture(BRIDGE)

    def test_spotlight(self):
        locations = [*ROOT.glob('build*/packages/include'), Path('/usr/include')]
        if os.environ.get('GLM_INCLUDE_DIR'):
            locations.insert(0, Path(os.environ['GLM_INCLUDE_DIR']))
        glm = next((p for p in locations if (p / 'glm/glm.hpp').is_file()), None)
        if not glm:
            self.skipTest('Set GLM_INCLUDE_DIR or supply the Autobuild glm package')
        run_fixture(SPOT, glm)

    def test_routes(self):
        manager = (VIEWER / 'llviewershadermgr.cpp').read_text(encoding='utf-8-sig')
        self.assertRegex(manager, r'bool splitLampCasterReady\(\)\s*\{\s*return sLocalCastersReady;\s*\}')
        self.assertIn('if (!rigged && sLocalCastersReady && LLPipeline::sLocalShadowPass == LLPipeline::LOCAL_SHADOW_STATIC)', manager)
        self.assertIn('sLocalCastersReady = loadLampCasters();', manager)
        projectors = (VIEWER / 'llprojectorshadows.cpp').read_text(encoding='utf-8-sig')
        setup = projectors.split('void LLProjectorShadows::setupLight(')[1].split('\n}')[0]
        self.assertIn('stored_spot(ref->drawn)', setup)
        self.assertIn('llshadowview::forTile(get_current_modelview()', setup)
        self.assertIn('&projection, splitLampCasterReady())', setup)
        self.assertIn('PROJ_SHADOW_MATRIX, 1, GL_FALSE, glm::value_ptr(lookup.fromEye)', setup)
        self.assertIn('PROJ_SHADOW_ORIGIN, 1, glm::value_ptr(lookup.originEye)', setup)
        dirty = (VIEWER / 'llshadowdirtyfeed.cpp').read_text(encoding='utf-8-sig')
        gates = dirty.split('bool LLShadowDirtyFeed::skipped(')[1].split('\n}')[0]
        self.assertIn('llshadowbridge::activityOwner(drawable, object, root)', gates)
        self.assertLess(gates.index('if (!owner) return false;'), gates.index('owner->isActive()'))
        self.assertIn('llshadowbridge::skip(of, rf, active, lamp, next)', gates)
        self.assertNotIn('drawable->isActive()', gates)


if __name__ == '__main__':
    unittest.main()
