# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""Which worn pieces cast a lamp shadow (llproxyvisibility.h, llproxymeshsource.h).

Two checks dropped whole pieces: a linked part whose own attachment state is 0, and a mesh with one joint number past
the shader's limit, which the visible avatar clamps. The test compiles the real functions with g++. The cases come from
scripts/tests/test_renderer_shadow_ownership.py of commit 3f2060c5a09.

    python3 scripts/tests/test_worn_lamp_parts.py
    VKSTORM_TEST_ROOT=PATH python3 scripts/tests/test_worn_lamp_parts.py   (another source tree)"""
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(os.environ.get('VKSTORM_TEST_ROOT') or Path(__file__).resolve().parents[2])
NEWVIEW = ROOT / 'indra/newview'

PARTS = r'''
#include <initializer_list>
#include <cassert>
struct Object
{
    bool dead = false, worn = false, hud = false, animated = false;
    const Object* parent = nullptr;
    bool isDead() const { return dead; }
    bool isAttachment() const { return worn; }
    bool isHUDAttachment() const { return hud; }
    bool isAnimatedObject() const { return animated; }
    const Object* getRootEdit() const { return parent ? parent : this; }
};
%s
int main()
{
    Object root, other, child;
    root.worn = other.worn = true;
    child.parent = &root;
    assert(wornLampPart(&root, &root));
    assert(!child.isAttachment() && wornLampPart(&child, &root)); // an unrigged linked part
    assert(!wornLampPart(&child, &other));
    assert(!wornLampPart<Object>(&child, nullptr) && !wornLampPart<Object>(nullptr, &root));
    for (auto flag : { &Object::dead, &Object::hud, &Object::animated })
        for (Object* object : { &root, &child })
        {
            object->*flag = true;
            assert(!wornLampPart(&child, &root));
            object->*flag = false;
        }
    root.worn = false;
    assert(!wornLampPart(&child, &root));
}
'''

JOINTS = r'''
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
using U32 = uint32_t;
using Word = uint32_t;
constexpr U32 LL_MAX_JOINTS_PER_MESH_OBJECT = 110;
struct LLVector4a { float data[4]; const float* getF32ptr() const { return data; } };
struct Vertex { std::array<Word, 4> joints; std::array<float, 4> weights; };
bool meshFinite(float x) { return std::isfinite(x); }
%s
int main()
{
    Vertex v;
    for (U32 j = 0; j < 256; ++j)
    {
        assert(unpackInfluences({ { float(j) + .25f, 4.5f, 3.25f, 255.f } }, 256, v));
        assert(v.joints[0] == std::min(j, 109u) && v.joints[1] == 4 && v.joints[2] == 3);
        assert(v.weights[0] == .25f && v.weights[1] == .5f && v.weights[2] == .25f);
        assert(!v.weights[3] && !v.joints[3]);
    }
    assert(!unpackInfluences({ { 138.25f, 0.f, 0.f, 0.f } }, 138, v)); // past the asset's own joints
    assert(!unpackInfluences({ { .5f, 0.f, 0.f, 0.f } }, 0, v));
    assert(!unpackInfluences({ { -.5f, 0.f, 0.f, 0.f } }, 110, v));
    assert(!unpackInfluences({ { 0.f, 1.f, 2.f, 3.f } }, 110, v));
    assert(!unpackInfluences({ { .25f, NAN, 0.f, 0.f } }, 110, v));
}
'''


def function(name, head):
    """The text of a function, from its head to its closing brace at column 0."""
    text = (NEWVIEW / name).read_text(encoding='utf-8')
    start = text.index(head)
    return text[start:text.index('\n}\n', start) + 3]


class WornLampParts(unittest.TestCase):
    def run_cpp(self, source):
        compiler = shutil.which('g++')
        if not compiler:
            if os.environ.get('CI'):
                self.fail('g++ not found on CI')
            self.skipTest('g++ not found; nothing was compiled or run')
        with tempfile.TemporaryDirectory() as tmp:
            cpp, exe = Path(tmp) / 'worn.cpp', Path(tmp) / 'worn.exe'
            cpp.write_text(source, encoding='utf-8')
            subprocess.run([compiler, '-std=c++20', str(cpp), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_linked_parts_are_worn(self):
        self.run_cpp(PARTS % function('llproxyvisibility.h', 'template<class Object>\nbool wornLampPart('))

    def test_joints_past_the_limit_are_clamped(self):
        self.run_cpp(JOINTS % function('llproxymeshsource.h', 'inline bool unpackInfluences('))

    def test_the_shadow_code_uses_them_and_the_shader_clamps_alike(self):
        geometry = (NEWVIEW / 'llproxygeometry.h').read_text(encoding='utf-8')
        self.assertIn('!wornLampPart<LLViewerObject>(v,root)', geometry)
        self.assertIn('volume(avatar,child.get(),root);', geometry)
        self.assertEqual(geometry.count('unpackInfluences(f.mWeights[j],sourceJoints,input)'), 2)
        # the closed skin: valid against all bones of the asset, then clamped as in the shader
        skins = (NEWVIEW / 'llproxyskins.h').read_text(encoding='utf-8')
        self.assertIn('unpackInfluences(face.weights[i],piece.joints,input)', skins)
        self.assertIn('made.joints=binding->mJointNames.size();', skins)
        self.assertIn('std::min<size_t>(binding->mJointNums.size(),LL_MAX_JOINTS_PER_MESH_OBJECT)', skins)
        shader = (NEWVIEW / 'app_settings/shaders/class1/avatar/objectSkinV.glsl').read_text(encoding='utf-8')
        self.assertIn('index = min(index, vec4(MAX_JOINTS_PER_MESH_OBJECT-1));', shader)


if __name__ == '__main__':
    unittest.main()
