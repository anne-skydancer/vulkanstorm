# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""The body another avatar casts under lamps (llproxyvisibility.h, llproxyfit.h, llproxygeometry.h).

A system body that an alpha layer or Bakes on Mesh hides casts nothing, for anyone. Another avatar's shadow comes from the
meshes it wears: reduced copies, the largest piece first, within a budget for each wearer. The test compiles the real
functions with g++ against small stubs; the mesh reducer is a stub that returns as many triangles as it is asked for.

    python3 scripts/tests/test_crowd_shadow_body.py
    VKSTORM_TEST_ROOT=PATH python3 scripts/tests/test_crowd_shadow_body.py   (another source tree)"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(os.environ.get('VKSTORM_TEST_ROOT') or Path(__file__).resolve().parents[2])
NEWVIEW = ROOT / 'indra/newview'

ORDER = r"""
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <vector>
%s
struct Piece { int name; float size; unsigned order; };
int main()
{
    // a body, the same body modelled in centimetres, an earring, a mesh without a box
    const float body = wornSize({ .5f, .3f, 1.8f }, { 1.f, 1.f, 1.f });
    assert(std::abs(wornSize({ 50.f, 30.f, 180.f }, { .01f, .01f, .01f }) - body) < 1.e-4f);
    const float ring = wornSize({ .02f, .02f, .02f }, { 1.f, 1.f, 1.f });
    assert(body > ring && ring > 0.f);
    assert(wornSize({ 0.f, 0.f, 0.f }, { 1.f, 1.f, 1.f }) == 0.f);
    assert(wornSize({ NAN, 1.f, 1.f }, { 1.f, 1.f, 1.f }) == 0.f);
    // the bind matrices of a body on a bone, turned a quarter; of the same body in centimetres; and of an earring on a
    // collision volume of scale .1 x .1 x .05, whose inverse is 10 x 10 x 20
    const float one[] = { 1.f, 1.f, 1.f }, volume[] = { .1f, .1f, .05f };
    const float turned[16] = { 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 3, 4, 5, 1 };
    const float small[16] = { .01f, 0, 0, 0, 0, .01f, 0, 0, 0, 0, .01f, 0, 0, 0, 0, 1 };
    const float inverse[16] = { 0, 10, 0, 0, 10, 0, 0, 0, 0, 0, 20, 0, 3, 4, 5, 1 };
    assert(std::abs(wornSize({ .5f, .3f, 1.8f }, bindAxes(turned, one)) - body) < 1.e-4f);
    assert(std::abs(wornSize({ 50.f, 30.f, 180.f }, bindAxes(small, one)) - body) < 1.e-4f);
    assert(std::abs(wornSize({ .02f, .02f, .02f }, bindAxes(inverse, volume)) - ring) < 1.e-6f);
    std::vector<Piece> pieces{ { 1, ring, 0 }, { 2, 0.f, 1 }, { 3, body, 2 }, { 4, ring, 3 }, { 5, body, 4 } };
    largestFirst(pieces);
    const int expected[] = { 3, 5, 1, 4, 2 };
    for (int i = 0; i < 5; ++i) assert(pieces[i].name == expected[i]);
    // each wearer is listed again within 32 frames and then every 32, and 64 wearers whose ids end differently never more than two in a frame
    int listed[96] = {};
    for (unsigned wearer = 0; wearer < 64; ++wearer)
    {
        unsigned frame = 7, next = nextPlan(frame, wearer);
        assert(next > frame && next <= frame + 32);
        for (; next < 96; next = nextPlan(next, wearer)) { ++listed[next]; assert(nextPlan(next, wearer) == next + 32); }
    }
    assert(*std::max_element(listed, listed + 96) == 2);
}
"""

FIT = r"""
#define LLPROXY_GEOMETRY_FIXTURE
#include "llproxygeometry.h"
#include <cassert>
using U32 = std::uint32_t; using U16 = std::uint16_t; using S32 = std::int32_t; using U64 = std::uint64_t;
struct LLUUID { int id; bool isNull() const { return !id; } bool operator<(const LLUUID& b) const { return id < b.id; } };
struct LLVolume
{
    LLUUID id; float detail;
    const LLVolume& getParams() const { return *this; }
    const LLUUID& getSculptID() const { return id; }
    U32 getSculptType() const { return 5; }
    float getDetail() const { return detail; }
};
struct LLVector4a { float data[4]; const float* getF32ptr() const { return data; } };
struct LLVolumeFace { S32 mNumVertices, mNumIndices; LLVector4a* mPositions; U16* mIndices; };
struct LLMeshOptimizer
{
    static inline int careful = 0, spatial = 0;
    static inline int stuck = 0; // the percentage the topology-aware reducer leaves of a seamed mesh
    static U64 simplify(U16* out, const U16* in, U64 count, const LLVector4a*, U64, U64, U64 target, float, bool sloppy, float*)
    {
        ++(sloppy ? spatial : careful);
        const U64 n = stuck && !sloppy ? count / 3 * stuck / 100 * 3 : std::min(count, target);
        std::copy_n(in, n, out);
        return n;
    }
};
#include "llproxyfit.h"
using namespace llproxy;
struct Mesh
{
    std::vector<LLVector4a> points;
    std::vector<U16> indices;
    LLVolume volume;
    LLVolumeFace face;
    Mesh(int id, U32 triangles, float detail) : points(3 * std::min(triangles, 20000u)), indices(3 * triangles), volume{ { id }, detail }
    {
        for (size_t i = 0; i < indices.size(); ++i) indices[i] = U16(i % points.size());
        face = { S32(points.size()), S32(indices.size()), points.data(), indices.data() };
    }
};
struct Crowd
{
    Fitted fit{ true };
    Positions positions; Indices indices;
    struct { U32 deferred = 0, fitted = 0, fittedTriangles = 0; } stats;
    U32 add(Mesh& mesh) // the triangles a wearer adds
    {
        static const std::array<float, 16> one{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        const auto before = indices.size();
        const auto read = [&](U16 j, Fitted::Bind& bind) { std::copy_n(mesh.points[j].data, 3, bind.position.begin()); return true; };
        const bool done = fit.append(mesh.volume, 0, mesh.face, true, 0u, positions, indices, read, [&](U32) { return one.data(); }, stats);
        assert(done == (indices.size() > before));
        return U32(indices.size() - before) / 3;
    }
};
int main()
{
    auto& careful = LLMeshOptimizer::careful;
    auto& spatial = LLMeshOptimizer::spatial;
    {   // the size of a copy, and which reducer makes it
        Crowd crowd;
        Mesh small(1, 60, 4), part(2, 6400, 4), dense(3, 60000, 4), seamed(4, 6400, 4), tiny(5, 8, 4);
        for (auto [mesh, triangles] : { std::pair{ &small, 20u }, { &part, 100u }, { &dense, 512u }, { &tiny, 0u } })
        {
            crowd.fit.begin();
            assert(crowd.add(*mesh) == triangles);
        }
        assert(careful == 2 && spatial == 1); // the dense one went straight to the fast reducer
        LLMeshOptimizer::stuck = 33;
        crowd.fit.begin();
        assert(crowd.add(seamed) == 100 && careful == 3 && spatial == 2);
        // 50 of 90 triangles is within twice the goal of 30, but a copy of more than half is never kept
        LLMeshOptimizer::stuck = 56;
        Mesh little(6, 90, 4);
        crowd.fit.begin();
        assert(crowd.add(little) == 30 && careful == 4 && spatial == 3);
        LLMeshOptimizer::stuck = 0;
    }
    {   // one body worn at three levels of detail in the same frame: one fit, then one better one
        Crowd crowd;
        Mesh low(1, 640, 1), middle(1, 1600, 2.5f), high(1, 6400, 4);
        careful = spatial = 0;
        for (int frame = 0; frame < 10; ++frame)
        {
            crowd.fit.begin();
            for (auto* mesh : { &high, &low, &middle, &high })
            {
                crowd.fit.nextWearer();
                assert(crowd.add(*mesh) == 100);
            }
        }
        assert(careful == 1 && !spatial);
        // out of the caster list for a while, and back
        for (int frame = 0; frame < 300; ++frame) crowd.fit.begin();
        crowd.fit.nextWearer();
        assert(crowd.add(low) == 100 && careful == 1);
        for (int frame = 0; frame < 700; ++frame) crowd.fit.begin();
        crowd.fit.nextWearer();
        assert(crowd.add(low) == 48 && careful == 2); // forgotten: the low one is fitted
        crowd.fit.begin();
        crowd.fit.nextWearer();
        assert(crowd.add(high) == 100 && careful == 3); // the better one arrives
    }
    {   // a budget for each wearer, and a limit on the cold work of a frame
        Crowd crowd;
        std::vector<Mesh> outfit;
        for (int i = 0; i < 8; ++i) outfit.emplace_back(i + 1, 60000, 4.f);
        for (auto& mesh : outfit) { mesh.face.mPositions = mesh.points.data(); mesh.face.mIndices = mesh.indices.data(); }
        careful = spatial = 0;
        for (int frame = 1; frame <= 8; ++frame)
        {
            crowd.fit.begin();
            crowd.fit.nextWearer();
            for (int i = 0; i < 8; ++i) // a face is waiting while its turn is still to come, not when it has no room
                assert(crowd.add(outfit[i]) == (i < std::min(frame, 7) ? 512 : 0) && crowd.fit.waiting == (i >= frame && i < 7 + (frame < 7)));
            assert(spatial == std::min(frame, 7)); // no work for the eighth: it would pass 3,720
        }
        for (int wearer = 0; wearer < 3; ++wearer)
        {
            crowd.fit.nextWearer();
            U32 total = 0;
            for (auto& mesh : outfit) total += crowd.add(mesh);
            assert(total == 7 * 512);
        }
        assert(spatial == 7 && !careful);
    }
}
"""


def source(name):
    return (NEWVIEW / name).read_text(encoding='utf-8')


class CrowdShadowBody(unittest.TestCase):
    def run_cpp(self, text):
        compiler = shutil.which('g++')
        if not compiler:
            if os.environ.get('CI'):
                self.fail('g++ not found on CI')
            self.skipTest('g++ not found; nothing was compiled or run')
        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp) / 'llmeshoptimizer.h').write_text('#pragma once\n', encoding='utf-8')
            cpp, exe = Path(tmp) / 'crowd.cpp', Path(tmp) / 'crowd.exe'
            cpp.write_text(text, encoding='utf-8')
            subprocess.run([compiler, '-std=c++20', '-I', tmp, '-I', str(NEWVIEW), str(cpp), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_the_largest_pieces_come_first(self):
        text = source('llproxyvisibility.h')
        start = text.index('inline std::array<float,3> bindAxes(')
        end = text.index('\n}\n', text.index('void largestFirst(')) + 3
        self.run_cpp(ORDER % text[start:end])

    def test_worn_copies_are_small_shared_and_kept(self):
        self.run_cpp(FIT)

    def test_a_hidden_system_body_casts_nothing(self):
        geometry = source('llproxygeometry.h')
        self.assertIn('const auto body=wearer ? BodyVisibility::read(avatar) : BodyVisibility{};', geometry)
        # it is const, and only its visible sections get the articulated person
        self.assertIn('const auto missing=own ? classic.append(avatar,body,positions,indices) : body;', geometry)
        self.assertEqual(len(re.findall(r'\bappendPerson\(', geometry)), 1)
        self.assertNotIn('addPerson', source('llproxyvisibility.h'))


if __name__ == '__main__':
    unittest.main()
