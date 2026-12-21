# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the live shadow motion journal, projector staging and frame scheduler."""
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
#include "llprojectorgrid.h"
#include "llshadowcasterdetail.h"
#include "llshadowmotion.h"
#include <cassert>

class LLViewerObject {};
using namespace llprojectorpool;
namespace grid = llprojectorgrid;

struct Image
{
    unsigned width = 0, generation = 0;
    bool valid = false;
};

struct Tile
{
    Image drawn;
    unsigned drawnFrame = 0, lamp = 32;
    Rect rect{};
    CellGrid grid{};
    Pose curPose{}, drawnPose{};
    grid::Stage<Image> stage;
    bool placed = true, lowres = false, layerRectValid = false;
    bool volumeValid = true, poseStale = false, lampMoving = false, pending = false;
};

void exercise(CellGrid shape)
{
    std::array<Tile, kMaxCells> tiles{};
    grid::Cells<Tile> cells{};
    for (unsigned idx = 0; idx < cells.size(); ++idx)
    {
        if (!shape.uses(idx)) continue;
        cells[idx] = &tiles[idx];
        tiles[idx].grid = shape;
        tiles[idx].rect = {idx * 512u, 0, 512};
    }
    unsigned captured = 0, copied = 0, frame = 100;
    auto capture = [&](Image& target) {
        target = {0, ++captured, true};
        return true;
    };
    auto copy = [&](Rect r) { assert(r.size >= kMinTile); ++copied; };
    auto submit = [&](Tile& t) {
        assert(t.stage.target.valid && t.stage.required && !t.stage.frame);
        t.stage.frame = ++frame;
        t.pending = false;
        return grid::publish(cells, copy);
    };
    auto budgeted = [&](bool moving) {
        unsigned submitted = 0;
        const auto count = static_cast<unsigned>(shape.count());
        while (submitted < count)
        {
            std::vector<StaticItem> cold;
            std::vector<DynamicItem> dynamic;
            for (unsigned idx = 0; idx < cells.size(); ++idx)
            {
                if (!cells[idx] || cells[idx]->stage.frame) continue;
                if (moving)
                {
                    // This lamp moves continuously. Freeze the in-flight pose.
                    cells[idx]->curPose.pos[0] += 1.f;
                    DynamicItem d;
                    d.key = idx;
                    d.last_cpu_ms = 1.5f;
                    d.age_frames = kDynamicDeadlineFrames + submitted;
                    dynamic.push_back(d);
                }
                else
                {
                    StaticItem s;
                    s.key = idx;
                    s.never_drawn = true;
                    s.last_cpu_ms = 1.5f;
                    cold.push_back(s);
                }
            }
            grid::begin(cells, capture);
            const auto busy = selectFrame(cold, dynamic, .1f, kAvatarDrawsMax, false);
            assert(busy.fixed.empty() && busy.dynamic.empty());
            const auto picks = selectFrame(cold, dynamic, kFrameCapMs, kAvatarDrawsMax, true);
            const auto& list = moving ? picks.dynamic : picks.fixed;
            assert(list.size() == 1); // only one over-cap progress draw
            ++submitted;
            const bool final = submitted == count;
            assert(submit(*cells[unpackKey(list.front())]) == final);
            assert(grid::complete(cells) == (moving || final));
            for (auto* t : cells) if (t)
            {
                assert(t->drawn.generation == unsigned(moving) + unsigned(final));
                assert(t->drawnPose.pos[0] == (moving && final ? 10.f : 0.f));
            }
        }
    };
    grid::begin(cells, capture);
    budgeted(false);
    assert(captured == 1 && copied == unsigned(shape.count()));
    for (int f = 0; f < 600; ++f)
    {
        grid::begin(cells, capture);
        for (const auto* t : cells) if (t) assert(!t->stage.required);
    }
    assert(captured == 1 && copied == unsigned(shape.count()));
    for (auto* t : cells) if (t)
    {
        t->curPose.pos[0] = 10.f;
        t->lampMoving = t->poseStale = true;
    }
    grid::begin(cells, capture);
    budgeted(true);
    assert(captured == 2 && copied == 2u * shape.count());
    for (auto* t : cells) if (t)
    {
        t->curPose.pos[0] = 10.0001f; // subthreshold drift
        t->lampMoving = t->poseStale = false;
    }
    auto& a = tiles[0];
    const unsigned adjacent = shape.uses(1) ? 1u : cellIndex(0, 1);
    auto& b = tiles[adjacent];
    a.pending = b.pending = true;
    grid::begin(cells, capture);
    assert(!submit(a));
    grid::dirty(a); // a caster moved again before B could be drawn
    a.pending = true;
    assert(!submit(b));
    assert(grid::complete(cells) && submit(a));
    assert(captured == 2 && copied == 2u * shape.count() + 2);
    assert(grid::complete(cells) && a.drawnPose.pos[0] == 10.f);
    // Neither an incomplete grid nor a "nearly identical" producer is coherent.
    cells[adjacent] = nullptr;
    assert(!grid::complete(cells));
    if (shape.faces)
    {
        // Same count, wrong face. It must neither stage nor publish.
        cells[5] = &b;
        a.pending = true;
        grid::begin(cells, capture);
        assert(!a.stage.target.valid && !grid::complete(cells));
        cells[5] = nullptr;
        cells[adjacent] = &b;
        grid::begin(cells, capture);
        std::swap(cells[5], cells[adjacent]);
        assert(!submit(a));
        std::swap(cells[5], cells[adjacent]);
        assert(grid::publish(cells, copy));
    }
    cells[adjacent] = &b;
    b.drawnPose = b.curPose;
    assert(!grid::complete(cells));
    b.drawnPose = a.drawnPose;
    // Allocation grows, then moves under repack pressure. Do not copy any
    // unwritten padding or rescale the border, even on a second transfer.
    Rect growth{8192, 0, 1024}, src = a.rect, dst = growth;
    assert(grid::transfer(a, src, dst) && src.size == 512 && dst.size == 512);
    grid::place(a, growth);
    assert(grid::complete(cells) && a.lowres && a.drawn.width == 512);
    grid::begin(cells, capture);
    a.stage.frame = ++frame;
    src = a.rect;
    Rect moved{9216, 0, 1024};
    dst = moved;
    assert(grid::transfer(a, src, dst) && src.size == 512 && dst.size == 512);
    grid::place(a, moved);
    assert(!a.stage.frame && a.stage.required && submit(a));
    assert(grid::complete(cells) && !a.lowres && a.drawn.width == 1024);
    src = a.rect;
    dst = {0, 0, 256};
    assert(!grid::transfer(a, src, dst));
    grid::place(a, dst);
    assert(!grid::complete(cells) && !a.drawnFrame && !a.drawn.valid);
    grid::begin(cells, capture);
    for (auto* t : cells) if (t) submit(*t);
    assert(grid::complete(cells) && a.drawn.width == 256);
}

void repack()
{
    // A cycle exchanging two L producers plus an unchanged tile whose S
    // already holds a newer, unpublished image. No full-atlas copy is safe.
    std::array<Tile, 3> records{};
    std::array<unsigned, 3> live{21, 22, 23}, scratch{31, 32, 33};
    std::vector<Move> moves;
    for (unsigned i = 0; i < records.size(); ++i)
    {
        auto& t = records[i];
        t.rect = {i * 512u, 0, 512};
        t.drawn = {256, 1, true};
        t.drawnFrame = 2;
        t.lowres = true;
        grid::Cells<const Tile> single{};
        single[0] = &t;
        assert(grid::complete(single));
        moves.push_back({i, t.rect, {(i == 2 ? i : 1 - i) * 512u, 0, 512}, true});
    }
    unsigned copies = 0;
    auto copy = [&](bool to_stage, Rect src, Rect dst) {
        ++copies;
        assert(src.size == 256 && dst.size == 256);
        if (to_stage) scratch[dst.x / 512] = live[src.x / 512];
        else live[dst.x / 512] = scratch[src.x / 512];
    };
    grid::repack(records, moves, copy);
    assert(copies == 4 && live[0] == 22 && live[1] == 21 && live[2] == 23 && scratch[2] == 33);
    for (Move& m : moves) m.dst = m.src;
    grid::repack(records, moves, copy);
    assert(copies == 4); // no copies for identical placements
}

void casterDetail()
{
    const Id128 volume{1, 2}, tree{1, 3};
    constexpr unsigned spot = 16, cube = 0x80000000u;
    std::array<unsigned, 4> views{spot, spot + 1, cube, cube + 3};
    do
    {
        CasterDetail pins;
        std::map<Id128, unsigned> counters;
        unsigned writes = 0;
        auto apply = [&](Id128 id, unsigned before, unsigned after) {
            assert(counters[id] == before);
            counters[id] = after;
            ++writes;
            return true;
        };
        auto draw = [&](unsigned key, bool includeTree) {
            pins.beginRender(key);
            pins.touch(key, volume);
            pins.touch(key, volume); // visible and drawable lists overlap
            if (includeTree) pins.touch(key, tree);
            pins.endRender(key);
        };
        for (auto key : views)
        {
            draw(key, key == spot);
            assert(counters.empty());
        }
        pins.prepare(apply);
        assert(writes == 2 && counters[volume] == 4 && counters[tree] == 1);
        for (auto key : views) draw(key, key == spot);
        pins.prepare(apply);
        assert(writes == 2);

        // A repack changes both owners without changing scene demand.
        pins.releaseTile(spot);
        draw(spot + 2, true);
        pins.prepare(apply);
        assert(writes == 2);
        draw(spot + 2, false);
        pins.releaseTile(cube);
        assert(counters[volume] == 4 && counters[tree] == 1);
        pins.prepare(apply);
        assert(writes == 4 && counters[volume] == 3 && counters[tree] == 0);

        // Unlink retires exactly the applied pins. A replacement with the
        // same UUID must see neither outstanding increments nor decrements.
        pins.releaseTile(cube + 3);
        assert(pins.forget(volume) == 3);
        counters[volume] = 0;
        draw(cube + 3, true);
        assert(!pins.forget(tree));
        pins.prepare(apply);
        assert(writes == 5 && counters[volume] == 1 && counters[tree] == 0);
        pins.releaseTile(cube + 3);
        assert(pins.forget(volume) == 1);
        counters[volume] = 0;
        pins.prepare(apply);
        assert(writes == 5 && !pins.pinnedObjects());

        // A new wearer can fail validation at preparation. It must be
        // discoverable again as soon as it returns to the fixed world.
        draw(spot, false);
        pins.prepare([](Id128, unsigned from, unsigned to) {
            assert(from == 0 && to == 1);
            return false;
        });
        assert(!pins.pinnedObjects());
        draw(spot, false);
        pins.prepare(apply);
        assert(counters[volume] == 1);
        draw(cube, true);
        pins.releaseTile(spot);
        pins.releaseTile(cube);
        pins.prepare(apply);
        assert(writes == 7 && !pins.pinnedObjects() && !counters[volume] && !counters[tree]);
    } while (std::next_permutation(views.begin(), views.end()));
}

void motion()
{
    using namespace llshadowmotion;
    LLViewerObject owner;
    DirtyList out;
    Journal<int> journal;
    Aabb box{{1, 2, 3}, {4, 5, 6}};
    std::vector<uint8_t> bytes{1, 2, 3};
    bool valid = true;
    auto inspect = [&](int, const LLViewerObject*, std::vector<uint8_t>& state, Aabb& b, bool) {
        b = box;
        state = bytes;
        return valid;
    };
    auto pair = [&](bool ordinary) {
        assert(journal.defer(1, &owner, box, DirtySource::Move, true, !ordinary, false, ordinary));
        assert(journal.defer(1, &owner, box, DirtySource::Partition, true, false, false));
    };
    auto finish = [&]() {
        journal.finish(out, inspect);
        return out.swapForApply();
    };
    for (bool ordinary : {false, true})
    {
        pair(ordinary);
        assert(!finish().empty()); // distinct proof domains
        for (int i = 0; i < 600; ++i)
        {
            pair(ordinary);
            assert(finish().empty());
        }
        pair(ordinary);
        out.push(box, Cause::Edit); // an independent event must survive
        assert(finish().size() == 1);
        pair(ordinary);
        ++bytes[1];
        assert(!finish().empty()); // rotation, material or stream changed in place
        const Aabb old = box;
        box.lo[0] += .25f;
        pair(ordinary);
        const auto both = finish();
        assert(both.size() == 2 && identical(old, both.front().box) && identical(box, both.back().box));
        pair(ordinary);
        valid = false;
        assert(!finish().empty());
        valid = true;
        pair(ordinary);
        assert(!finish().empty());
    }
    assert(!journal.defer(1, &owner, box, DirtySource::Other, true, false, false));
    assert(journal.defer(1, &owner, box, DirtySource::Move, true, true, false));
    assert(!finish().empty()); // unpaired
    pair(false);
    journal.cancel(out);
    assert(!finish().empty());
    bytes.resize(Journal<int>::maxSnapshot + 1);
    for (int n = 0; n < 2; ++n)
    {
        pair(false);
        assert(!finish().empty());
    }
    uint8_t vertex[48]{};
    uint16_t index[3]{0, 1, 2};
    auto stream = [&](size_t limit) {
        bytes.clear();
        return opaqueStream(bytes, limit, vertex, sizeof(vertex), 0,
            reinterpret_cast<uint8_t*>(index), sizeof(index), 0, 3, 0, 3);
    };
    assert(stream(54) && bytes.size() == 54);
    assert(!stream(53));
    index[2] = 3;
    assert(!stream(54));
}

int main()
{
    casterDetail();
    repack();
    exercise({1, 4});
    exercise({2, 3});
    exercise({4, 4});
    assert(!projectorGrid(1.05, 1.05, true).cells());
    assert(projectorGrid(14., 14., false) == gridOf(14., 14.));
    const double modest = std::tan(1.65 * .5);
    assert(projectorGrid(modest, modest, true) == gridOf(modest, modest));
    const auto horizontal = projectorGrid(2.051, 1., true);
    const auto vertical = projectorGrid(.9, 14., true);
    const auto both = projectorGrid(1.001, 14., true);
    assert(horizontal.faces == 7 && horizontal.count() == 3);
    assert(vertical.faces == 25 && vertical.count() == 3 && vertical != horizontal);
    assert(both.faces == 31 && both.count() == 5 && both.guard() == 16);
    for (double x : {.5, 1., 1.001, 1.05, 1.1, 2., 2.1, 3.2, 14., 45.})
        for (double y : {.5, 1., 1.001, 1.05, 1.1, 2., 2.1, 3.2, 14., 45.})
        {
            const auto shape = projectorGrid(x, y, true);
            const auto planar = gridOf(x, y);
            assert(shape.count() <= 5);
            assert(bool(shape.faces) == (planar.gu > 2 || planar.gv > 2));
            if (shape.faces)
            {
                assert(shape.uses(0) && !shape.uses(5));
                assert(shape.uses(1) == (x > 1.) && shape.uses(2) == (x > 1.));
                assert(shape.uses(3) == (y > 1.) && shape.uses(4) == (y > 1.));
            }
        }
    exercise(horizontal);
    exercise(vertical);
    exercise(both);
    motion();
}
'''


class ShadowCache(unittest.TestCase):
    def test_motion_and_projector_grids(self):
        TEMP.mkdir(exist_ok=True)
        env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
        compiler = os.environ.get('CXX') or shutil.which('cl.exe') or shutil.which('g++') or 'clang++'
        with tempfile.TemporaryDirectory(dir=TEMP, prefix='shadow-cache-') as name:
            work = Path(name)
            source = work / 'cache.cpp'
            source.write_text(FIXTURE, encoding='utf-8')
            exe = work / 'cache.exe'
            if Path(compiler).stem.lower() in ('cl', 'clang-cl'):
                args = ['/nologo', '/std:c++17', '/EHsc', '/W4', '/WX', '/I' + str(VIEWER), '/Fe:' + str(exe)]
            else:
                args = ['-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', VIEWER, '-o', exe]
            subprocess.run([compiler, *args, source], cwd=work, env=env, check=True, timeout=60)
            subprocess.run([exe], cwd=work, env=env, check=True, timeout=10)


if __name__ == '__main__':
    unittest.main()
