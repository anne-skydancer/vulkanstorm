// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++20 -O2 -Wall -Wextra -Werror virtual_pages_test.cpp -o virtual_pages_test
#include "../../../indra/newview/llshadowpagetable.h"
#include "../../../indra/newview/llpointshadowgrid.h"
#include "../../../indra/newview/llshadowreceiver.h"
#include <cassert>
#include <iostream>
#include <map>
#include <set>
#include <utility>
using namespace llshadowpages;

struct Tile
{
    uint32_t lamp = 1, cell = 0, drawnFrame = 2, base = 512;
    llprojectorpool::CellGrid grid{6,1};
    Rect rect{};
    llshadowreceiver::Request receiver;
    llprojectorpool::Pose drawnPose;
    bool placed = true, lowres = false;
    struct { bool valid = true, isPoint = true; uint32_t width = pitch; } drawn;
};

int main()
{
    using namespace llprojectorpool;
    const auto fixed = 8192ull*8192*24;
    Table pages(32768,8192,fixed+60*bytes);
    assert(pages.blocks.size()==60);
    assert(cellInterior(pitch,kCellGuard)==512);
    unsigned backed = 0;
    auto commit = [&](Rect r,bool on) {
        assert(r.x%128==0 && r.y%128==0 && r.size==2176);
        assert(pages.outside(r) && r.x+r.size<=32768 && r.y+r.size<=32768);
        if (on) ++backed;
        else { assert(backed); --backed; }
        return true;
    };
    std::set<std::pair<unsigned,unsigned>> occupied;
    std::vector<Group> cubes;
    Group request{};
    for (unsigned i=0; i<118; ++i)
    {
        assert(pages.take(6,kCellGuard,request,commit));
        cubes.push_back(request);
        for (auto r : request)
        {
            assert(r.size==544 && pages.outside(r));
            assert(occupied.emplace(r.x,r.y).second);
        }
    }
    for (unsigned i=0; i<146; ++i)
    {
        const auto guard = i%2 ? 0u : kCellGuard;
        assert(pages.take(1,guard,request,commit));
        const auto r = request.front();
        assert(r.size==512+2*guard && occupied.emplace(r.x,r.y).second);
    }
    assert(occupied.size()==854 && backed==54);
    for (const auto& cube : cubes)
        for (const auto& r : cube) assert(pages.give(r) && !pages.give(r));
    pages.trim(commit);
    assert(backed==10);
    for (unsigned i=0; i<118; ++i) assert(pages.take(6,kCellGuard,request,commit));
    assert(backed==54);
    // A group spanning two slabs must not use the first four free
    // addresses unless backing for the remaining two also succeeded.
    Table pressure(16384,8192,fixed+2*bytes);
    for (int i=0; i<2; ++i) assert(pressure.take(6,kCellGuard,request,commit));
    auto previous = request;
    assert(!pressure.take(6,kCellGuard,request,[](Rect,bool) { return false; }));
    assert(previous==request && pressure.blocks[0].used==0xfff && !pressure.blocks[1].resident);
    for (int i=0; i<3; ++i) assert(pressure.take(6,kCellGuard,request,commit));
    assert(!pressure.take(6,kCellGuard,request,commit));
    assert(!pressure.give({0,0,512}) && !pressure.take(7,0,request,commit));
    Table damaged(16384,8192,fixed+bytes);
    assert(damaged.take(1,0,request,commit));
    assert(damaged.give(request[0]));
    damaged.trim([](Rect,bool) { return false; });
    assert(damaged.blocks.front().quarantined && !damaged.take(1,0,request,commit));

    std::map<unsigned,Tile> tiles;
    for (unsigned i=0; i<6; ++i)
    {
        auto& t=tiles[i];
        t.cell=i;
        t.rect=cubes[0][i];
        t.receiver.update(true,0.);
        auto whole = [&]() { return llpointgrid::completeCube(tiles.begin(),tiles.end(),1); };
        assert(whole()==(i==5));
    }
    auto whole = [&]() { return llpointgrid::completeCube(tiles.begin(),tiles.end(),1); };
    assert(!llshadowreceiver::assign(tiles,8192,0,[](const auto&) { return true; }));
    for (auto& [id,t] : tiles)
    {
        assert(t.receiver.target==512);
        t.drawn.width=512;
        assert(!whole());
        t.drawn.width=pitch;
        t.drawnPose.pos[0]=1.f;
        assert(!whole());
        t.drawnPose.pos[0]=0.f;
        t.placed=false;
        assert(!whole());
        t.placed=true;
        assert(whole());
    }
    std::cout << "PASS 118 complete bulbs + 146 projector faces, 54 slabs, atomic pressure fallback, six-face publication\n";
}
