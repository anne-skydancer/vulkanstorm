// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++20 -Wall -Wextra -Werror -O2 projector_grid_test.cpp -o projector_grid_test
#include "../../../indra/newview/llprojectorgrid.h"
#include "../../../indra/newview/llprojectorgroup.h"
#include <array>
#include <cstdlib>
#include <iostream>
#include <map>
#include <vector>

namespace
{
using namespace llprojectorpool;
constexpr llprojectorgrid::Policy proxy{true}, previous{false};

void check(bool value, int line)
{
    if (value) return;
    std::cerr << "Projector grid failure on line " << line << '\n';
    std::exit(1);
}
#define REQUIRE(test) check((test),__LINE__)

struct Tile
{
    CellGrid grid{5,1};
    Rect rect{};
    bool placed = false, volumeValid = true, layerRectValid = false;
    bool lowres = false, pending = false;
    struct { bool valid = false, isPoint = false; uint32_t width = 0; } drawn;
    uint32_t lamp = 1, cell = 0, drawnFrame = 0;
    Pose curPose, drawnPose;
};

void publish(Tile& t)
{
    REQUIRE(t.placed && t.volumeValid);
    t.drawn = {true,llpointgrid::point(t.grid),t.rect.size};
    t.drawnPose = t.curPose;
    t.drawnFrame++;
    t.pending = t.lowres = false;
    REQUIRE(proxy.ready(t));
}

void transitions()
{
    for (int faces : {1,5,6})
    for (uint32_t src : {64u,128u,256u,512u})
    for (uint32_t dst : {64u,128u,256u,512u})
    for (bool dirty : {false,true})
    {
        Tile t;
        t.grid.gu = faces;
        proxy.place(t,{0,0,src});
        REQUIRE(!proxy.ready(t) && !proxy.requireRepair(t)); // no producer yet
        publish(t);
        t.pending = dirty;
        const Rect dest{512,0,dst};
        const Move plan{0,t.rect,dest,src == dst};
        const bool point = faces == 6;
        const bool fits = point ? src == dst : src <= dst;
        REQUIRE(previous.canMove(t,dst) == (!point || src == dst));
        REQUIRE(previous.transfer(t,plan).copy == (src == dst));
        REQUIRE(proxy.canMove(t,dst) == fits);
        if (fits)
        {
            const auto m = proxy.transfer(t,plan);
            REQUIRE(m.copy && m.src == t.rect && m.dst.x == dest.x && m.dst.size == src);
        }
        proxy.place(t,dest);
        REQUIRE(t.pending == dirty && t.rect == dest && proxy.ready(t) == fits);
        REQUIRE(proxy.requireRepair(t) == (!point && !fits));
        if (fits)
        {
            REQUIRE(proxy.width(t) == src && t.lowres == (src < dst));
            REQUIRE(previous.width(t) == dst);
            REQUIRE(cellInterior(proxy.width(t),t.grid.guard()) == src - (faces == 1 ? 0u : 32u));
        }
        else
        {
            // A failed refresh and an immediate second move back to the
            // original width cannot restore the lost producer.
            REQUIRE(!proxy.canMove(t,src) && !t.drawn.valid && !t.drawnFrame);
            proxy.place(t,{0,0,src});
            REQUIRE(!proxy.ready(t) && proxy.requireRepair(t) == !point);
        }
        publish(t);
        REQUIRE(!proxy.requireRepair(t) && proxy.width(t) == t.rect.size);
    }
}

// Model both fixed atlas channels, with a unique token at every texel
// including all four guard bands. All repack reads come from S before L
// is copied back. Deliberately leave stale bytes outside the footprint.
constexpr unsigned side = 512;
using Pixel = std::array<uint32_t,2>;
using Atlas = std::vector<Pixel>;
Pixel token(unsigned owner, unsigned x, unsigned y)
{
    return {owner*side*side+y*side+x,owner*side*side+x*side+y};
}
void copy(const Atlas& from, Atlas& to, const Move& m)
{
    REQUIRE(m.copy && m.src.size == m.dst.size);
    for (auto r : {m.src,m.dst}) REQUIRE(r.x+r.size <= side && r.y+r.size <= side);
    for (unsigned y=0; y<m.src.size; ++y)
        for (unsigned x=0; x<m.src.size; ++x)
            to[(m.dst.y+y)*side+m.dst.x+x] = from[(m.src.y+y)*side+m.src.x+x];
}

void repack()
{
    std::array<Tile,5> tiles;
    tiles[1].grid.gu = 1;
    tiles[3].grid.gu = tiles[4].grid.gu = 6;
    BuddyAtlas buddy(side);
    Atlas fixed(side*side),live(side*side);
    constexpr unsigned before[] = {64,128,128,64,128};
    constexpr unsigned after[] = {256,256,64,64,64};
    std::vector<LayoutRequest> requests;
    for (unsigned i=0; i<tiles.size(); ++i)
    {
        auto& t = tiles[i];
        Rect slot;
        REQUIRE(buddy.alloc(before[i],slot));
        proxy.place(t,slot);
        publish(t);
        for (unsigned y=0; y<slot.size; ++y)
            for (unsigned x=0; x<slot.size; ++x)
                fixed[(slot.y+y)*side+slot.x+x] = token(i+1,x,y);
        if (i == 0)
        {
            // First grow locally. A second growth is requested this frame.
            REQUIRE(buddy.alloc(128,slot) && proxy.canMove(t,slot.size));
            auto m = proxy.transfer(t,{i,t.rect,slot,false});
            copy(fixed,live,m);
            copy(live,fixed,{i,m.dst,m.dst,true});
            buddy.free(t.rect);
            proxy.place(t,slot);
            REQUIRE(t.lowres && proxy.width(t) == 64);
        }
        requests.push_back({i,after[i],true,t.rect,proxy.canMove(t,after[i])});
    }
    const auto rejected = planRepack(requests,128);
    REQUIRE(!rejected.ok && rejected.moves.empty() && proxy.ready(tiles[0]));
    const auto plan = planRepack(requests,side);
    REQUIRE(plan.ok && plan.moves.size() == 3);
    for (const auto& allocation : plan.moves)
    {
        const auto m = proxy.transfer(tiles[allocation.key],allocation);
        REQUIRE(m.dst.size == before[m.key]);
        copy(fixed,live,m);
    }
    fixed = live;
    for (unsigned i=0; i<tiles.size(); ++i)
    {
        auto& t = tiles[i];
        proxy.place(t,plan.placed[i]);
        REQUIRE(proxy.ready(t) == (i != 2 && i != 4));
        REQUIRE(proxy.requireRepair(t) == (i == 2));
        if (!proxy.ready(t)) continue;
        REQUIRE(t.rect.size == after[i] && proxy.width(t) == before[i]);
        for (unsigned y=0; y<proxy.width(t); ++y)
            for (unsigned x=0; x<proxy.width(t); ++x)
                REQUIRE(fixed[(t.rect.y+y)*side+t.rect.x+x] == token(i+1,x,y));
    }
    auto& t = tiles[0];
    REQUIRE(proxy.canMove(t,64));
    proxy.place(t,{0,0,64});
    REQUIRE(proxy.ready(t) && !t.lowres); // producer still fits exactly
}

void groupFailure()
{
    for (uint32_t mask : {7u,25u,31u})
    {
        std::map<unsigned,Tile> records;
        std::array<Tile*,5> cells{};
        for (unsigned i=0; i<5; ++i)
        {
            if (!(mask & (1u<<i))) continue;
            auto& t = records[16+i];
            t.cell = i;
            proxy.place(t,{128*i,0,128});
            publish(t);
            cells[i] = &t;
        }
        Tile& ref = *cells[0];
        Tile& sideTile = *cells[mask == 25 ? 3 : 1];
        REQUIRE(proxy.complete(ref,cells,mask));
        REQUIRE(!proxy.complete(ref,cells,mask & ~(1u<<sideTile.cell)));
        proxy.place(sideTile,{0,256,64});
        REQUIRE(proxy.requireRepair(sideTile));
        const auto failed = llprojectorgroup::finish(records,[](Tile&) {});
        REQUIRE(failed.incomplete == 1 && !proxy.complete(ref,cells,mask));
        REQUIRE(previous.complete(ref,cells,mask)); // the older path retains its own policy
        auto eligible = cells;
        eligible[sideTile.cell] = nullptr;
        REQUIRE(!proxy.complete(ref,eligible,mask));
        REQUIRE(proxy.requireRepair(sideTile));
        const auto success = llprojectorgroup::finish(records,publish);
        REQUIRE(success.repairs == 1 && !success.incomplete && proxy.complete(ref,cells,mask));
        sideTile.drawnPose.pos[0] = .002f;
        REQUIRE(!proxy.complete(ref,cells,mask));
        sideTile.drawnPose = ref.drawnPose;
        sideTile.drawn.width = 0;
        REQUIRE(!proxy.ready(sideTile) && proxy.requireRepair(sideTile));
        publish(sideTile);
        REQUIRE(proxy.complete(ref,cells,mask));
    }
}
}

int main()
{
    transitions();
    repack();
    groupFailure();
    std::cout << "96 grid transitions, guarded repack, failure, retry and projector publication passed\n";
}
