# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""What an alpha layer hides of the system body casts no lamp shadow (llproxyvisibility.h, llproxyclassic.h, llproxyperson.h).

The owner, 2026-12-28: "Alpha masks (of any kind) on system bodies prevent the system body or body part from being displayed."
The test takes the viewer's own lower body (character/avatar_lower_body.llm), gives it a skin that hides the feet, as the
alpha layer of a pair of shoes does, and compiles the real functions with g++ against small stubs: the reduced body of the own
avatar must lose the feet and nothing else, and so must the figure that stands for other avatars.

    python3 scripts/tests/test_alpha_hides_body.py
    VKSTORM_TEST_ROOT=PATH python3 scripts/tests/test_alpha_hides_body.py   (another source tree)"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(os.environ.get('VKSTORM_TEST_ROOT') or Path(__file__).resolve().parents[2])
NEWVIEW = ROOT / 'indra/newview'

CPP = r"""
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <utility>
#include <vector>
using U8 = std::uint8_t; using U16 = std::uint16_t; using U32 = std::uint32_t; using U64 = std::uint64_t; using S32 = std::int32_t;
#define CHECK(x) do { if (!(x)) { std::printf("line %%d: %%s\n", __LINE__, #x); return 1; } } while (0)

struct LLVector2 { float mV[2]; LLVector2 operator+(const LLVector2& b) const { return { { mV[0] + b.mV[0], mV[1] + b.mV[1] } }; }
                   LLVector2 operator*(float k) const { return { { mV[0] * k, mV[1] * k } }; } };
struct LLVector4a { float data[4]; const float* getF32ptr() const { return data; } };
// a skin of 512 x 512 places; hidden where the mask is 0
struct LLImageGL
{
    static constexpr int N = 512;
    std::vector<U8> mask = std::vector<U8>(N * N, 1); U32 name = 1;
    U32 getTexName() const { return name; }
    static int place(float u) { return std::min(N - 1, int((u - std::floor(u)) * N)); }
    bool getMask(const LLVector2& uv) const { return mask[place(uv.mV[1]) * N + place(uv.mV[0])] != 0; }
};
struct LLJoint { int number; int getJointNum() const { return number; } };
struct LLSkinJoint { LLJoint* mJoint; };
struct LLJointRenderData { LLSkinJoint* mSkinJoint; };
typedef S32 LLPolyFace[3];
struct LLPolyMeshSharedData {};
struct LLPolyMesh
{
    std::vector<LLVector4a> coords; std::vector<LLVector2> uv; std::vector<float> weights; std::vector<std::array<S32, 3>> faces;
    std::vector<LLJointRenderData*> mJointRenderData; LLPolyMeshSharedData shared;
    U32 getNumVertices() const { return U32(coords.size()); } S32 getNumFaces() const { return S32(faces.size()); }
    const LLPolyFace* getFaces() const { return reinterpret_cast<const LLPolyFace*>(faces.data()); }
    const LLVector4a* getCoords() const { return coords.data(); } const LLVector2* getTexCoords() const { return uv.data(); }
    const LLPolyMeshSharedData* getSharedData() const { return &shared; } LLPolyMesh* getReferenceMesh() { return this; }
    bool hasWeights() const { return !weights.empty(); } const float* getWeights() const { return weights.data(); }
};
struct LLAvatarJointMesh
{
    LLPolyMesh* mesh; const LLImageGL* skin; int id;
    LLPolyMesh* getMesh() { return mesh; } const LLImageGL* activeTextureImage() const { return skin; }
    bool getValid() const { return true; } S32 getMeshID() const { return id; }
};
struct LLAvatarJoint { std::vector<LLAvatarJointMesh*> mMeshParts; };
namespace LLAvatarAppearanceDefines { enum EMeshIndex { MESH_ID_HAIR, MESH_ID_HEAD, MESH_ID_EYELASH, MESH_ID_UPPER_BODY, MESH_ID_LOWER_BODY }; }
using LLUUID = int;
struct LLVOAvatar
{
    LLAvatarJoint groups[5]; LLUUID getID() const { return 7; }
    const LLAvatarJoint* getMeshLODGroup(LLAvatarAppearanceDefines::EMeshIndex id) const { return &groups[id]; }
};
// keeps the first triangles of the list: the test looks at which triangles reach the reducer
struct LLMeshOptimizer
{
    static inline std::vector<U16> given;
    static U64 simplify(U16* out, const U16* in, U64 count, const LLVector4a*, U64, U64, U64 target, float, bool, float*)
    { given.assign(in, in + count); std::copy_n(in, std::min(count, target), out); return std::min(count, target); }
};
namespace llproxy
{
inline bool bounded(float x) { return std::abs(x) < 1.e6f; }
namespace person {
%(sections)s
}
%(triangle)s
%(limbs)s
%(recipe)s
}
using namespace llproxy;

int main(int, char** argv)
{
    std::ifstream file(argv[1], std::ios::binary);
    const std::vector<char> b((std::istreambuf_iterator<char>(file)), {});
    size_t at = 24;
    const bool weighted = b[at], detail = b[at + 1];
    at += 2 + 12 + 12 + 1 + 12;
    const auto read = [&](auto& value) { std::memcpy(&value, b.data() + at, sizeof(value)); at += sizeof(value); };
    U16 n; read(n);
    LLPolyMesh body; body.coords.resize(n); body.uv.resize(n); body.weights.resize(n);
    for (auto& p : body.coords) { float v[3]; read(v); p = { { v[0], v[1], v[2], 1.f } }; }
    at += 24u * n;
    for (auto& t : body.uv) read(t.mV);
    if (detail) at += 8u * n;
    CHECK(weighted);
    for (float& w : body.weights) read(w);
    U16 f; read(f); body.faces.resize(f);
    for (auto& t : body.faces) for (S32& i : t) { U16 v; read(v); i = v; }

    // The bones in the order of LLAvatarJointMesh::setupJoint: a parent without a bone of its own before each new chain
    LLJoint joints[] = { { 0 }, { 107 }, { 108 }, { 109 }, { 112 }, { 113 }, { 114 } };
    LLSkinJoint skins[7]; LLJointRenderData bones[7], parent{ nullptr };
    for (int i = 0; i < 7; ++i) { skins[i] = { &joints[i] }; bones[i] = { &skins[i] }; }
    body.mJointRenderData = { &parent, &bones[0], &bones[1], &bones[2], &bones[3], &parent, &bones[4], &bones[5], &bones[6] };

    const float ankle = .1f; // metres above the sole
    LLImageGL skin;
    const auto paint = [&](auto hides)
    {   // every place of the skin that a triangle takes which `hides`
        std::fill(skin.mask.begin(), skin.mask.end(), U8(1)); ++skin.name;
        for (const auto& t : body.faces)
        {
            if (!hides(t)) continue;
            const LLVector2 a = body.uv[t[0]], c = body.uv[t[1]], d = body.uv[t[2]];
            for (int i = 0; i <= 60; ++i) for (int j = 0; i + j <= 60; ++j)
            {
                const LLVector2 p = a * ((60 - i - j) / 60.f) + c * (i / 60.f) + d * (j / 60.f);
                skin.mask[LLImageGL::place(p.mV[1]) * LLImageGL::N + LLImageGL::place(p.mV[0])] = 0;
            }
        }
    };
    const auto height = [&](const auto& t) { return std::max({ body.coords[t[0]].data[2], body.coords[t[1]].data[2], body.coords[t[2]].data[2] }); };
    const auto foot = [&](const auto& t) { return height(t) < ankle; };

    LLAvatarJointMesh lower{ &body, &skin, LLAvatarAppearanceDefines::MESH_ID_LOWER_BODY };
    LLVOAvatar avatar; avatar.groups[LLAvatarAppearanceDefines::MESH_ID_LOWER_BODY].mMeshParts = { &lower };
    using S = person::Sections;
    constexpr U32 feet = S::FOOT | S::FOOT << S::limbs;
    HiddenLimbs limbs;
    const auto figure = [&] { S s; limbs.apply(avatar, 1, s); return s; };

    // no alpha layer: everything as before
    Recipe recipe;
    CHECK(recipe.select(body, &skin) && !recipe.hidden && LLMeshOptimizer::given.size() == 3u * f);
    CHECK(!figure().gone && figure().lower);

    // shoes: the feet go, all of them, and little else
    paint(foot);
    CHECK(recipe.select(body, &skin) && !recipe.hidden);
    size_t cut = 0, feetTriangles = 0;
    for (const auto& t : body.faces) feetTriangles += foot(t);
    cut = f - LLMeshOptimizer::given.size() / 3;
    CHECK(feetTriangles > 100 && cut >= feetTriangles && cut < feetTriangles + 40);
    for (size_t i = 0; i < LLMeshOptimizer::given.size(); i += 3)
        CHECK(!foot(std::array<S32, 3>{ LLMeshOptimizer::given[i], LLMeshOptimizer::given[i + 1], LLMeshOptimizer::given[i + 2] }));
    CHECK(figure().gone == feet && figure().lower);
    CHECK(S{}.vertices() - figure().vertices() == 220 && S{}.indices() - figure().indices() == 3 * 432);

    // one shoe: both feet lie on the same place of the skin, so both go, on screen too
    paint([&](const auto& t) { return foot(t) && body.coords[t[0]].data[1] > 0.f; });
    CHECK(figure().gone == feet);

    // boots to above the knee: feet and shins, not the thighs
    paint([&](const auto& t) { return height(t) < .56f; });
    CHECK((figure().gone & feet) == feet && (figure().gone & (S::SHIN | S::SHIN << S::limbs)) == (S::SHIN | S::SHIN << S::limbs));
    CHECK(!(figure().gone & (S::THIGH | S::THIGH << S::limbs | S::HIPS)));

    // the whole part: nothing is cast, and that is not a failure
    paint([](const auto&) { return true; });
    CHECK(recipe.select(body, &skin) && recipe.hidden && recipe.indices.empty());
    CHECK(!figure().lower && figure().upper && figure().head);

    // the alpha layer comes off: all is back
    paint([](const auto&) { return false; });
    CHECK(recipe.select(body, &skin) && !recipe.hidden && LLMeshOptimizer::given.size() == 3u * f && !figure().gone && figure().lower);

    // no skin yet: as without an alpha layer
    lower.skin = nullptr;
    CHECK(recipe.select(body, nullptr) && !recipe.hidden && !figure().gone && figure().lower);
    std::printf("%%zu triangles of the feet, %%zu cut of %%u\n", feetTriangles, cut, unsigned(f));
}
"""


def source(name):
    return (NEWVIEW / name).read_text(encoding='utf-8')


def block(text, start, end):
    a = text.index(start)
    return text[a:text.index(end, a) + len(end)]


class AlphaHidesBody(unittest.TestCase):
    def test_hidden_feet_cast_nothing(self):
        compiler = shutil.which('g++')
        if not compiler:
            if os.environ.get('CI'):
                self.fail('g++ not found on CI')
            self.skipTest('g++ not found; nothing was compiled or run')
        classic = source('llproxyclassic.h')
        cpp = CPP % {
            'sections': block(source('llproxyperson.h'), 'struct Sections\n', '\n};\n'),
            'triangle': block(source('llproxyvisibility.h'), 'template<class Shown,class UV>\n', '\n}\n'),
            'limbs': block(classic, 'struct SkinName\n', '\n};\n') + block(classic, 'inline LLAvatarJointMesh* bodyMesh(', '\n}\n')
                     + block(classic, 'class HiddenLimbs\n', '\n};\n'),
            'recipe': block(classic, '    struct Recipe\n', '\n    };\n'),
        }
        with tempfile.TemporaryDirectory() as tmp:
            path, exe = Path(tmp) / 'body.cpp', Path(tmp) / 'body.exe'
            path.write_text(cpp, encoding='utf-8')
            subprocess.run([compiler, '-std=c++20', '-O1', str(path), '-o', str(exe)], check=True)
            done = subprocess.run([str(exe), str(NEWVIEW / 'character/avatar_lower_body.llm')], capture_output=True, text=True)
            self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
            print(done.stdout.strip())

    def test_the_figure_is_asked(self):
        geometry = source('llproxygeometry.h')
        self.assertIn('if (sections.indices()) limbs.apply(avatar,frame,sections);', geometry)
        # a body that is hidden as a whole never gets the crude shell
        self.assertRegex(geometry, r'if \(!sections\.indices\(\)\) \{\}\s+else if \(appendPerson')
        self.assertIn('recipe.select(*mesh,joint.activeTextureImage())', source('llproxyclassic.h'))


if __name__ == '__main__':
    unittest.main()
