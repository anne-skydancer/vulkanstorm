# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""The body another avatar casts under lamps (crowdBody in llproxyvisibility.h).

A mesh body hides the system body. For other avatars the worn meshes are only coarse shells under a cap, so without the
articulated person in the hidden sections the shadow had gaps: hands and a head outline, no legs or torso. The test
compiles the real functions against small stubs with g++.

    python3 scripts/tests/test_crowd_shadow_body.py
    VKSTORM_TEST_ROOT=PATH python3 scripts/tests/test_crowd_shadow_body.py   (another source tree)"""
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(os.environ.get('VKSTORM_TEST_ROOT') or Path(__file__).resolve().parents[2])
NEWVIEW = ROOT / 'indra/newview'

STUB = r'''
#include <cstdio>
#include <list>
#include <map>
#include <vector>
typedef unsigned char U8;
namespace LLAvatarAppearanceDefines
{
enum EMeshIndex { MESH_ID_HAIR, MESH_ID_HEAD, MESH_ID_EYELASH, MESH_ID_UPPER_BODY, MESH_ID_LOWER_BODY,
                  MESH_ID_EYEBALL_LEFT, MESH_ID_EYEBALL_RIGHT, MESH_ID_SKIRT };
enum ETextureIndex { TEX_HEAD_BAKED, TEX_UPPER_BAKED, TEX_LOWER_BAKED, TEX_EYES_BAKED, TEX_SKIRT_BAKED, TEX_HAIR_BAKED };
}
struct LLWearableType { enum EType { WT_SKIRT }; };
namespace llproxy { namespace person { struct Sections { bool head, upper, lower; }; }
'''

MAIN = r'''
}
struct Object
{
    bool rigged = false, dead = false, animesh = false;
    std::list<Object*> children;
    bool isRiggedMesh() const { return rigged; }
    bool isDead() const { return dead; }
    bool isAnimatedObject() const { return animesh; }
    const std::list<Object*>& getChildren() const { return children; }
};
struct Point
{
    bool hud = false;
    std::vector<Object*> mAttachedObjects;
    bool getIsHUDAttachment() const { return hud; }
};
struct Avatar { std::map<int, Point*> mAttachmentPoints; };

static void show(const Avatar& avatar, unsigned visible)
{
    llproxy::BodyVisibility body;
    body.visible = visible;
    const auto s = llproxy::crowdBody(avatar, body).sections();
    printf("%d%d%d\n", s.head, s.upper, s.lower);
}
int main()
{
    using namespace LLAvatarAppearanceDefines;
    const unsigned head = 1u << MESH_ID_HEAD, whole = head | 1u << MESH_ID_UPPER_BODY | 1u << MESH_ID_LOWER_BODY;
    Object prim, rigged, linked, dead, animesh;
    rigged.rigged = dead.rigged = dead.dead = animesh.rigged = animesh.animesh = true;
    linked.children = { &prim, &rigged };
    Point worn, hud, rigid, child, gone, pet;
    worn.mAttachedObjects = { &prim, &rigged };
    hud.mAttachedObjects = { &rigged };
    hud.hud = true;
    rigid.mAttachedObjects = { &prim };
    child.mAttachedObjects = { &linked };
    gone.mAttachedObjects = { nullptr, &dead };
    pet.mAttachedObjects = { &animesh };
    show({ { { 1, &rigid }, { 2, &worn } } }, 0);
    show({ { { 1, &child } } }, 0);
    show({ { { 1, &worn } } }, head);
    show({ { { 1, &rigid }, { 2, nullptr } } }, 0);
    show({ { { 1, &hud } } }, 0);
    show({ { { 1, &gone } } }, 0);
    show({ { { 1, &pet } } }, 0);
    show({ { { 1, &rigid } } }, head);
    show({}, whole);
}
'''


def functions():
    """BodyVisibility to the end of crowdBody, as written in the viewer."""
    text = (NEWVIEW / 'llproxyvisibility.h').read_text(encoding='utf-8')
    start = text.index('struct BodyVisibility\n')
    return text[start:text.index('\n}\n', text.index('BodyVisibility crowdBody(')) + 3]


class CrowdShadowBody(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shutil.which('g++')
        if not compiler:
            if os.environ.get('CI'):
                raise AssertionError('g++ not found on CI')
            raise unittest.SkipTest('g++ not found; crowdBody was not compiled or run')
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / 'crowd.cpp'
            program = Path(tmp) / 'crowd.exe'
            source.write_text(STUB + functions() + MAIN, encoding='utf-8')
            subprocess.run([compiler, '-std=c++20', str(source), '-o', str(program)], check=True)
            cls.rows = subprocess.run([str(program)], check=True, capture_output=True, text=True).stdout.split()

    def test_a_mesh_body_keeps_a_whole_person(self):
        self.assertEqual(self.rows[0:3], ['111', '111', '111'])

    def test_a_hidden_body_without_worn_rigged_mesh_stays_hidden(self):
        self.assertEqual(self.rows[3:7], ['000', '000', '000', '000'])

    def test_visible_sections_are_kept(self):
        self.assertEqual(self.rows[7:9], ['100', '111'])

    def test_only_other_avatars_use_it(self):
        geometry = (NEWVIEW / 'llproxygeometry.h').read_text(encoding='utf-8')
        self.assertIn('if (!own && !avatar.isControlAvatar()) body=crowdBody(avatar,body);', geometry)
        self.assertEqual(geometry.count('crowdBody(avatar'), 1)


if __name__ == '__main__':
    unittest.main()
