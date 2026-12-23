# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the viewer's local lamp ownership checks against small scene graphs."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
VIEW = ROOT / 'indra/newview'
PIPE = (VIEW / 'pipeline.cpp').read_text(encoding='utf-8-sig')

SCENE = r'''
#include <cassert>
struct LLViewerObject {
    bool dead{}, avatar{}, worn{}, hud{}, animated{}, control{};
    const LLViewerObject* parent{};
    bool isDead() const { return dead; }
    bool isAvatar() const { return avatar; }
    bool isAttachment() const { return worn; }
    bool isHUDAttachment() const { return hud; }
    bool isAnimatedObject() const { return animated; }
    bool getAvatar() const { return control; }
    const LLViewerObject* getRootEdit() const { return parent ? parent : this; }
};
struct LLDrawable {
    const LLViewerObject* object;
    bool dead{};
    bool isDead() const { return dead; }
    const LLViewerObject* getVObj() const { return object; }
};
namespace LLViewerRegion { enum { WORLD, PARTITION_AVATAR, PARTITION_CONTROL_AV, PARTITION_HUD }; }
struct Bridge { LLDrawable* mDrawable; };
struct Partition {
    int mPartitionType;
    Bridge* bridge;
    Bridge* asBridge() { return bridge; }
};
struct LLSpatialGroup {
    Partition* part;
    bool mAvatarp{};
    Partition* getSpatialPartition() { return part; }
};
struct Info { bool mAvatar{}, mSkinInfo{}; };
'''

CHECK = r'''
int main() {
    LLViewerObject root{}, child{};
    child.parent = &root;
    LLDrawable drawable{&child};
    Bridge bridge{&drawable};
    Partition part{LLViewerRegion::WORLD, &bridge};
    LLSpatialGroup group{&part};
    assert(fixedLampGroup(group));
    assert(!fixedLampBridge(nullptr));
    assert(!llproxy::fixedWorldObject(nullptr));
    for (auto flag : {&LLViewerObject::dead, &LLViewerObject::avatar, &LLViewerObject::worn,
                      &LLViewerObject::hud, &LLViewerObject::animated, &LLViewerObject::control}) {
        root.*flag = true;
        assert(llproxy::movingLampRoot(child.getRootEdit()) == !root.dead);
        assert(!llproxy::fixedWorldObject(&child));
        assert(!llproxy::fixedWorldObject(&root));
        assert(!fixedLampGroup(group));
        root.*flag = false;
        assert(!llproxy::movingLampRoot(child.getRootEdit()));
        assert(fixedLampGroup(group));
    }
    // A linked shoe or garment has only the root attachment flag.
    LLViewerObject other{};
    other.worn = true;
    root.worn = true;
    assert(llproxy::wornLampPart(&root, &root));
    assert(!child.isAttachment() && llproxy::wornLampPart(&child, &root));
    assert(!fixedLampGroup(group));
    assert(!llproxy::wornLampPart(&child, &other));
    child.parent = &other;
    assert(!llproxy::wornLampPart(&child, &root));
    assert(llproxy::wornLampPart(&child, &other));
    child.parent = &root;
    for (auto flag : {&LLViewerObject::hud, &LLViewerObject::animated, &LLViewerObject::dead}) {
        root.*flag = true;
        assert(!llproxy::wornLampPart(&child, &root));
        root.*flag = false;
        child.*flag = true;
        assert(!llproxy::wornLampPart(&child, &root));
        child.*flag = false;
    }
    root.worn = false;
    assert(!llproxy::wornLampPart(&child, &root));
    assert(fixedLampGroup(group));
    child.worn = true;
    assert(!fixedLampGroup(group));
    child.worn = false;
    drawable.dead = true;
    assert(!fixedLampGroup(group));
    part.bridge = nullptr;
    assert(fixedLampGroup(group));
    group.mAvatarp = true;
    assert(!fixedLampGroup(group));
    group.mAvatarp = false;
    for (int type : {LLViewerRegion::PARTITION_AVATAR, LLViewerRegion::PARTITION_CONTROL_AV,
                     LLViewerRegion::PARTITION_HUD}) {
        part.mPartitionType = type;
        assert(!fixedLampGroup(group));
    }
    group.part = nullptr;
    assert(!fixedLampGroup(group));
    for (bool avatar : {false,true}) for (bool skin : {false,true}) {
        Info info{avatar,skin};
        assert(submit(true, &info) == (!avatar && !skin));
        assert(submit(false, &info));
    }
    assert(!submit(true, nullptr));
}
'''


class LampOwnership(unittest.TestCase):
    def test_worn_palette(self):
        skin = (VIEW / 'llproxyskin.h').read_text(encoding='utf-8-sig')
        geo = (VIEW / 'llproxygeometry.h').read_text(encoding='utf-8-sig')
        self.assertEqual(geo.count('pose::unpackInfluences(f.mWeights[j],sourceJoints,input)'), 2)
        shader = (VIEW / 'app_settings/shaders/class1/slang/world/objectSkinV.glsl').read_text()
        self.assertIn('clamp(floor(weight4), vec4(0.0), vec4(109.0))', shader)
        # Exercise the two CPU paths' shared decoder with the actual shader limit.
        source = r'''
#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>
using U32 = uint32_t;
constexpr U32 LL_MAX_JOINTS_PER_MESH_OBJECT = 110;
struct LLVector4a {
    float data[4];
    const float* getF32ptr() const { return data; }
};
''' + skin[skin.index('struct Vertex'):skin.index('// LLMatrix4a stores')] + \
            skin[skin.index('inline bool unpackInfluences'):skin.index('inline bool appendJoint')] + r'''
int main() {
    Vertex v;
    for (U32 j = 0; j < 256; ++j) {
        assert(unpackInfluences({{float(j)+.25f, 4.5f, 3.25f, 255.f}}, 256, v));
        assert(v.joints[0] == std::min(j,109u) && v.joints[1] == 4 && v.joints[2] == 3);
        assert(v.weights[0] == .25f && v.weights[1] == .5f && v.weights[2] == .25f);
        assert(!v.weights[3] && !v.joints[3]);
    }
    assert(unpackInfluences({{138.25f, 110.25f, 0.f, 0.f}}, 139, v));
    assert(v.joints[0] == 109 && v.joints[1] == 109 && v.weights[0] == .5f && v.weights[1] == .5f);
    assert(!unpackInfluences({{138.25f, 0.f, 0.f, 0.f}}, 138, v));
    assert(!unpackInfluences({{4.25f, 0.f, 0.f, 0.f}}, 4, v));
    assert(!unpackInfluences({{.5f, 0.f, 0.f, 0.f}}, 0, v));
    assert(!unpackInfluences({{-.5f, 0.f, 0.f, 0.f}}, 110, v));
    assert(!unpackInfluences({{0.f, 1.f, 2.f, 3.f}}, 110, v));
    assert(!unpackInfluences({{.25f, NAN, 0.f, 0.f}}, 110, v));
    assert(!unpackInfluences({{.25f, INFINITY, 0.f, 0.f}}, 110, v));
}
'''
        self.compile_and_run(source, 'c++20')

    def test_graph(self):
        ownership = (VIEW / 'llshadowownership.h').read_text(encoding='utf-8')
        helpers = PIPE[PIPE.index('static bool fixedLampBridge'):PIPE.index('void LLPipeline::markVisible(')]
        guard = PIPE[PIPE.index('if (proxy_fixed && (!info'):PIPE.index('sCull->pushDrawInfo(j->first, info);')]
        source = ('#include <initializer_list>\n' + SCENE + ownership[ownership.index('namespace llproxy'):]
                  + helpers + 'bool submit(bool proxy_fixed, Info* info) {\n'
                  + guard.replace('continue;', 'return false;') + 'return true;\n}\n' + CHECK)
        self.compile_and_run(source, 'c++17')

    def compile_and_run(self, source, standard):
        compiler = shutil.which('clang++') or shutil.which('g++')
        self.assertIsNotNone(compiler)
        temp = ROOT / '.fixture-tmp'
        temp.mkdir(exist_ok=True)
        env = dict(os.environ, TEMP=str(temp), TMP=str(temp), TMPDIR=str(temp))
        with tempfile.TemporaryDirectory(dir=temp) as directory:
            cpp = Path(directory) / 'ownership.cpp'
            cpp.write_text(source, encoding='utf-8')
            exe = cpp.with_suffix('.exe')
            subprocess.run([compiler, '-std=' + standard, '-Wall', '-Wextra', '-Werror', cpp, '-o', exe],
                           check=True, env=env, timeout=120)
            subprocess.run([exe], check=True, env=env, timeout=20)

    def test_fixed_invalidation(self):
        dirty = (VIEW / 'llshadowdirtyfeed.cpp').read_text(encoding='utf-8-sig')
        geometry = (VIEW / 'llproxygeometry.h').read_text(encoding='utf-8-sig')
        self.assertIn('volume(avatar,child.get(),root)', geometry)
        self.assertIn('!wornLampPart(v,root)', geometry)
        self.assertIn('sValidateMotion = on;', dirty)
        self.assertNotIn('on && sparse', dirty)
        self.assertIn('root != object && llproxy::movingLampRoot(root)', dirty)
        self.assertIn('llproxy::movingLampRoot(object->getRootEdit())', dirty)
        lamps = (VIEW / 'llprojectorshadows.cpp').read_text(encoding='utf-8-sig')
        select = lamps.index('picks = selectFrame(')
        self.assertLess(lamps.index('mPoints->prepare('), select)
        self.assertLess(select, lamps.index('mPoints->render('))
        self.assertIn('cube.finish(ms, frameLedger())', lamps)
        self.assertIn('if (unpackPool(pk) == llshadowpages::CubeWork::pool)', lamps)
        self.assertEqual(lamps.count('LLShadowDirtyFeed::Owner::Points, true'), 1)
        self.assertLess(lamps.index('mPoints = std::make_unique<PointPool>()'),
                        lamps.index('LLShadowDirtyFeed::Owner::Points, true'))

    def test_routes(self):
        self.assertIn('sLocalShadowPass == LOCAL_SHADOW_STATIC && llproxy::enabled() && !fixedLampBridge(root)', PIPE)
        self.assertIn('const bool proxy_fixed = sLocalShadowPass == LOCAL_SHADOW_STATIC && llproxy::enabled();', PIPE)
        self.assertIn('proxy_fixed && !fixedLampGroup(*group)', PIPE)
        projectors = (VIEW / 'llprojectorshadows.cpp').read_text(encoding='utf-8-sig')
        pins = projectors[projectors.index('void LLProjectorShadows::pinDrawable('):]
        self.assertLess(pins.index('mProxyActive && !llproxy::fixedWorldObject(object)'), pins.index('mPins.touch('))
        shadow = PIPE[PIPE.index('void LLPipeline::renderShadow('):]
        self.assertIn('const bool proxy_lamp = sLocalShadowPass != LOCAL_SHADOW_NONE && llproxy::enabled();', shadow)
        self.assertLess(shadow.index('if (proxy_lamp && sLocalShadowPass == LOCAL_SHADOW_DYNAMIC) return;'),
                        shadow.index('stateSort('))
        self.assertRegex(shadow, r'if \(proxy_lamp\)\s*\{\s*pushRenderTypeMask\(\);\s*'
                         r'clearRenderTypeMask\(RENDER_TYPE_AVATAR, RENDER_TYPE_CONTROL_AV, END_RENDER_TYPES\);'
                         r'\s*\}\s*renderGeomShadow\(shadow_cam\);\s*if \(proxy_lamp\) popRenderTypeMask\(\);')
        gltf = (VIEW / 'gltfscenemanager.cpp').read_text(encoding='utf-8-sig')
        walk = gltf[gltf.index('const bool proxy_lamp'):gltf.index('render(*asset, variant, pass, masks,')]
        self.assertRegex(walk, r'LLPipeline::sLocalShadowPass != LLPipeline::LOCAL_SHADOW_NONE &&\s*llproxy::enabled\(\)')
        self.assertNotIn('MULTI_UV', walk)
        self.assertLess(walk.index('mObjects.erase('), walk.index('if (proxy_lamp && !llproxy::fixedWorldObject('))
        self.assertLess(walk.index('fixedWorldObject('), walk.index('gGL.pushMatrix()'))

    def test_precision_routes(self):
        manager = (VIEW / 'llviewershadermgr.cpp').read_text(encoding='utf-8-sig')
        self.assertIn('if (!rigged && sLocalCastersReady && LLPipeline::sLocalShadowPass == LLPipeline::LOCAL_SHADOW_STATIC)', manager)
        self.assertIn('local.uniform1f(LLShaderMgr::SHADOW_LOCAL_ALPHA_CUTOFF, LLLocalShadowGL::kLocalAlphaCutoff)', manager)
        for suffix, layout, count in (('Shadow', 'Solid', 1), ('TreeShadow', 'Tree', 1),
                                      ('ShadowAlphaMask', 'Mask', 2), ('ShadowFullbrightAlphaMask', 'Mask', 1),
                                      ('ShadowGLTFAlphaMask', 'PBR', 1), ('ShadowGLTFAlphaBlend', 'PBR', 1)):
            name = 'gDeferred' + suffix + 'Program'
            self.assertIn(name + ', "slang/lamp/local' + layout + '.glsl"', manager)
            self.assertEqual(PIPE.count('shadowCasterProgram(' + name + ', rigged).bind(rigged);'), count)
        blends = PIPE[PIPE.index('auto blendProgram ='):PIPE.index('void LLPipeline::renderMaskedObjects')]
        self.assertIn('sLocalShadowPass == LOCAL_SHADOW_STATIC ? cache.writer() : 0', blends)
        self.assertIn('pbr ? gDeferredShadowGLTFAlphaBlendProgram : gDeferredShadowAlphaMaskProgram', blends)
        self.assertIn(': &shadowCasterProgram(base, false)', blends)
        for flag, layout in [('true', 'PBR'), ('false', 'Mask')]:
            self.assertEqual(blends.count('blendProgram(' + flag + ').bind(false);'), 1)
            self.assertIn('slang/lamp/local' + layout + '.glsl', manager[manager.index('bool loadTintCasters()'):
                                                                      manager.index('bool loadLampCasters()')])
        for pool, shader in (('terrain', 'gDeferredShadowProgram'), ('tree', 'gDeferredTreeShadowProgram')):
            code = (VIEW / ('lldrawpool' + pool + '.cpp')).read_text(encoding='utf-8-sig')
            self.assertEqual(code.count('shadowCasterProgram(' + shader + ')'), 2)
            self.assertNotIn(shader + '.bind(', code)
        # Native assets use node transforms. Their own vertex already splits
        # the two operations and cannot consume the ordinary volume layout.
        gltf = (VIEW / 'app_settings/shaders/class1/gltf/pbrmetallicroughnessV.glsl').read_text(encoding='utf-8')
        self.assertIn('mat = modelview_matrix * mat;', gltf)
        self.assertIn('vec4 vert = projection_matrix * vec4(pos, 1.0);', gltf)


if __name__ == '__main__':
    unittest.main()
