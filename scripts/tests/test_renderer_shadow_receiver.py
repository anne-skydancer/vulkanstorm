# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the production projector receiver policy and guarded cell staging."""
import unittest

if __package__:
    from .test_renderer_shadow_lookup import VIEWER, run_fixture
else:
    from test_renderer_shadow_lookup import VIEWER, run_fixture


FIXTURE = r'''
// The Linux viewer includes Xlib before the lamp headers.
#define None 0L
#include "llshadowreceiver.h"
#undef None
#include "llprojectorgrid.h"
#include <cassert>

namespace demand = llshadowreceiver;
namespace grid = llprojectorgrid;
using namespace llprojectorpool;
using demand::Priority;

struct Image
{
    unsigned width = 0;
    bool valid = false;
};

struct Tile
{
    unsigned lamp = 0, base = 64;
    CellGrid grid{};
    demand::Request receiver;
    Image drawn;
    unsigned drawnFrame = 0;
    Rect rect{};
    Pose curPose{}, drawnPose{};
    grid::Stage<Image> stage;
    bool placed = true, lowres = false, layerRectValid = false;
    bool volumeValid = true, poseStale = false, lampMoving = false, pending = false;
};

void reach()
{
    const float origin[]{0,0,0}, fwd[]{0,0,-1}, right[]{1,0,0}, up[]{0,1,0};
    const auto beam = makePyramid(origin,fwd,right,up,2.f,1.f,.1f,20.f);
    // A receiver just across the split still intersects the left guard.
    const CellGrid shape{2,1};
    const auto c = cellTanRect(shape,2.,1.,0,0,cellInterior(512,shape.guard()),shape.guard());
    const auto left = makeFrustumPyramid(origin,fwd,right,up,
        float(c.x0),float(c.x1),float(c.y0),float(c.y1),.1f,20.f);
    const Aabb seam{{.05f,-.5f,-3.f},{.08f,.5f,-2.f}};
    assert(intersects(left,seam) && demand::reaches(seam,origin,5.f,beam));
    assert(!demand::reaches(seam,origin,1.f,beam));
    assert(!demand::reaches({{-1,-1,1},{1,1,2}},origin,5.f,beam));
    assert(!demand::reaches({{7,-1,-3},{8,1,-2}},origin,20.f,beam));
    demand::Request r;
    r.update(true,false,7.);
    r.update(false,true,7.999);
    assert(r.priority == Priority::Wearer);
    r.update(false,true,8.);
    assert(r.priority == Priority::Crowd);
    r.update(false,false,8.001);
    assert(r.priority == Priority::Inactive);
}

void budget()
{
    std::map<unsigned,Tile> lamps;
    for (unsigned i=0; i<4; ++i)
    {
        auto& t = lamps[i];
        t.lamp = 1;
        t.grid = {2,2};
        t.receiver.update(false,true,1.);
    }
    Tile& own = lamps[4];
    own.lamp = 2;
    own.receiver.update(true,false,1.);
    demand::assign(lamps,2048,0);
    assert(own.receiver.target == 512); // first despite later lamp id
    for (unsigned i=0; i<4; ++i) assert(lamps.at(i).receiver.target == 256);
    // Ordinary sizing controls its level. Extra demand cannot displace it.
    own.base = 1024;
    demand::assign(lamps,1024,0);
    for (const auto& pair : lamps) assert(!pair.second.receiver.target);
    assert(demand::width(own.base,0,own.receiver) == 1024);
    demand::assign(lamps,1024,2);
    assert(own.receiver.target == 512);
    for (unsigned i=0; i<4; ++i) assert(!lamps.at(i).receiver.target);
    lamps.clear();
    for (unsigned i=0; i<65; ++i)
    {
        auto& t = lamps[i];
        t.lamp = i;
        t.receiver.update(true,false,1.);
    }
    demand::assign(lamps,8192,0);
    uint64_t area = 0;
    std::vector<LayoutRequest> requests;
    for (const auto& pair : lamps)
    {
        const unsigned n = pair.second.receiver.target;
        assert(n == (pair.first < 63 ? 512u : 256u));
        area += n*n;
        LayoutRequest q;
        q.key = pair.first;
        q.size = n;
        requests.push_back(q);
    }
    assert(area <= 8192u*8192u/4 && planRepack(requests,8192).ok);
}

void resize(CellGrid shape)
{
    std::array<Tile,kMaxCells> tiles{};
    grid::Cells<Tile> cells{};
    const unsigned count = unsigned(shape.count());
    unsigned slot = 0;
    for (unsigned i=0; i<count; ++i)
    {
        auto& t = tiles[i];
        t.grid = shape;
        while (slot < kMaxCells && !shape.uses(slot)) ++slot;
        assert(slot < kMaxCells);
        cells[slot++] = &t;
        t.rect = {i*128,0,128};
        t.drawn = {128,true};
        t.drawnFrame = 1;
    }
    auto capture = [](Image& image) { image.valid = true; return true; };
    auto render = [&](unsigned old, unsigned next) {
        unsigned writes = 0;
        for (unsigned i=0; i<count; ++i)
        {
            assert(grid::complete(cells));
            for (auto* t : cells) if (t)
            {
                assert(t->drawn.width == old);
                assert(t->stage.required && t->stage.target.width == next);
            }
            tiles[i].stage.frame = i+2;
            const bool last = i+1 == count;
            const bool done = grid::publish(cells,[&](Rect r) { assert(r.size == next); ++writes; });
            assert(done == last && writes == (last ? count : 0));
        }
        for (auto* t : cells) if (t) assert(t->drawn.width == next);
    };
    for (unsigned i=0; i<count; ++i)
    {
        grid::place(tiles[i],{i*512,512,512});
        grid::begin(cells,capture,512);
        if (i+1 < count) for (auto* t : cells) if (t) assert(!t->stage.required);
    }
    render(128,512);
    grid::begin(cells,capture,128);
    render(512,128);
    for (unsigned i=0; i<count; ++i)
    {
        Rect src = tiles[i].rect, dst{i*128,0,128};
        assert(grid::transfer(tiles[i],src,dst) && src.size == 128);
        grid::place(tiles[i],dst);
        grid::begin(cells,capture,128);
        for (auto* t : cells) if (t) assert(!t->stage.required && grid::ready(*t));
    }
    // A forced repack while a larger generation is partially written
    // invalidates every staged cell before the smaller one can publish.
    for (unsigned i=0; i<count; ++i) grid::place(tiles[i],{i*512,512,512});
    grid::begin(cells,capture,512);
    tiles[0].stage.frame = 99;
    grid::place(tiles[count-1],{0,0,256});
    grid::begin(cells,capture,256);
    for (auto* t : cells) if (t) assert(!t->stage.frame);
    render(128,256);
}

int main()
{
    reach();
    budget();
    resize({1,1});
    resize({4,4});
    resize(projectorGrid(14.,.8,true));
    resize(projectorGrid(.8,14.,true));
    resize(projectorGrid(14.,14.,true));
}
'''


class ShadowReceiver(unittest.TestCase):
    def test_projectors(self):
        run_fixture(FIXTURE)

    def test_snapshot_and_width(self):
        source = (VIEWER / 'llprojectorshadows.cpp').read_text(encoding='utf-8-sig')
        update = source.split('void LLProjectorShadows::update(LLCamera& camera)')[1].split('\n}')[0]
        self.assertEqual(update.count('casting_avatars()'), 1)
        self.assertLess(update.index('casting_avatars()'), update.index('layoutChanged()'))
        self.assertIn('llproxy::pass.prepare(frame,casters)', update)
        self.assertIn('rec.receiver.update(wearer, crowd, now_s)', update)
        self.assertIn('llshadowreceiver::assign(mRecords, mAtlasSize, mLevel.level())', source)
        self.assertIn('tile_proj(g, rec.grid, rec.ci, rec.cj, width)', source)
        self.assertGreaterEqual(source.count('rec.stage.target.valid ? rec.stage.target.width : rec.rect.size'), 2)


if __name__ == '__main__':
    unittest.main()
