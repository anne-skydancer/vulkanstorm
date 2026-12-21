// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++20 -O2 -Wall -Wextra -Werror point_pages.cpp -o virtual_pages_test
#include "../../indra/newview/llshadowpagetable.h"
#include <cassert>
#include <iostream>
#include <map>
#include <set>
#include <utility>
using namespace llshadowpages;

int main()
{
    using namespace llprojectorpool;
    const auto fixed = 8192ull*8192*sizeof(float);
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


    std::vector<unsigned> order{0,1,2,3,4,5,6};
    auto eligible=[](unsigned key){return key;};
    auto resident=[](unsigned key){return key>=2 && key<=5;};
    assert(selectLamps(order,0,4,eligible,resident).empty());
    assert(selectLamps(order,3,4,eligible,resident)==std::vector<unsigned>({1,2}));
    assert(selectLamps(order,7,0,eligible,resident).empty());
    order={6,2,3,4,5,1};
    assert(selectLamps(order,4,4,eligible,resident)==std::vector<unsigned>({6,2,3,4}));
    // Keep an existing page after a one-place swap at the dense cap.
    order={1,2,3,4,5,6,7,8,9};
    auto allExceptEight=[](unsigned key){return key!=8;};
    assert(selectLamps(order,9,8,eligible,allExceptEight)==std::vector<unsigned>({1,2,3,4,5,6,7,9}));

    // At 142 m a 10 m lamp can still illuminate a receiver 128 m away.
    assert(reaches(false,142.f,10.f,128.f));
    assert(!reaches(false,144.f,10.f,128.f));
    assert(reaches(true,155.f,10.f,128.f));
    assert(!reaches(true,156.f,10.f,128.f));
    struct Cube { uint32_t seen; bool published, eligible; };
    std::map<int,Cube> held{{1,{6,true,true}},{2,{7,false,true}},{3,{5,true,false}},
                            {4,{3,false,true}},{5,{5,true,true}}};
    auto hold=[](const Cube& c) { return c.eligible; };
    auto release=[&](int key) { assert(held.erase(key)); };
    retain(held,7,1,hold,release);
    assert(held.size()==2 && held.count(1) && held.count(2));
    assert(held.at(1).seen==6); // residency alone never permits a stale lookup
    retain(held,7,0,hold,release);
    assert(held.size()==1 && held.count(2));
    retain(held,8,0,hold,release);
    assert(held.empty());

    Table depthOnly(10*slab,0,96*bytes);
    assert(depthOnly.blocks.size()==96);
    std::set<std::pair<unsigned,unsigned>> addresses;
    for (unsigned i=0; i<256; ++i)
    {
        assert(depthOnly.take(6,kCellGuard,request,[](Rect,bool){return true;}));
        for (auto r:request) assert(addresses.emplace(r.x,r.y).second);
    }
    assert(addresses.size()==6*256);
    assert(!depthOnly.take(6,kCellGuard,request,[](Rect,bool){return true;}));
    std::cout << "PASS 256 full lamps at 512, no partial group on overflow, quarantine on trim failure\n";
}
