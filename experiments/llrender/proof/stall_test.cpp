// SPDX-License-Identifier: GPL-3.0-or-later
// Host-only. Drive the display accounting with synthetic nanosecond stamps.
#include "../../../indra/newview/render_extract/m5_stall.h"
#include "../../../indra/newview/render_extract/teardown.h"
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <thread>

namespace render_extract::m5::teardown
{
Batch* batch() noexcept
{
    static thread_local Batch b;
    return currentFrame && currentFrame->world ? &b : nullptr;
}
}

namespace
{
using namespace render_extract::m5;
constexpr StallTick origin=12'000'000'000;
constexpr unsigned index(Phase p) { return static_cast<unsigned>(p); }

void check(bool ok,const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

void attribution()
{
    StallSample s;
    s.start=s.previous=origin;
    const auto root=s.enter(Phase::display,origin+5);
    const auto display=s.enter(Phase::lighting,origin+15);
    const auto lighting=s.enter(Phase::paletteWait,origin+25);
    const auto wait=s.enter(Phase::paletteWait,origin+32);
    s.change(wait,origin+46);
    s.change(lighting,origin+80);
    // Two clock reads may coincide. Count the call even for a zero-length wait.
    const auto again=s.enter(Phase::paletteWait,origin+84);
    s.change(again,origin+84);
    s.change(display,origin+103);
    s.change(root,origin+131);
    s.change(Phase::other,origin+146);

    check(s.current==Phase::other && s.wall()==146,"frame boundaries");
    check(s.elapsed[index(Phase::other)]==20,"unscoped time before and after display");
    check(s.elapsed[index(Phase::display)]==38,"display includes child time");
    check(s.elapsed[index(Phase::lighting)]==33,"lighting includes wait time");
    check(s.elapsed[index(Phase::paletteWait)]==55,"nested wait double counted");
    check(std::accumulate(s.elapsed.begin(),s.elapsed.end(),StallTick{})==s.wall(),"lost or duplicated time");
    check(s.calls[index(Phase::display)]==1 && s.calls[index(Phase::lighting)]==1 &&
          s.calls[index(Phase::paletteWait)]==3,"nested call counts");
    check(std::accumulate(s.calls.begin(),s.calls.end(),0u)==5,"return counted as entry");
}

void removals()
{
    using namespace teardown;
    check(!step(Step::walk),"cleanup outside a frame");
    StallSample frame;
    currentFrame=&frame;
    check(!batch(),"signed out");
    frame.world=true;
    auto& b=*batch();
    check(!step(Step::walk),"unrelated cleanup");
    auto* parent=b.begin(origin);
    auto& first=b.events[0];
    first.change(Step::mark,origin+2);
    auto* nested=b.begin(origin+9);
    b.active->change(Step::compact,origin+14);
    b.end(nested,origin+20);
    first.change(Step::circuit,origin+26);
    b.end(parent,origin+29);
    check(b.size==2 && !b.active && first.wall==29 && first.nested==11 &&
          first.ns[static_cast<unsigned>(Step::mark)]==13 && b.events[1].wall==11,
          "nested teardown accounting");
    check(std::accumulate(first.ns.begin(),first.ns.end(),StallTick{})+first.nested==first.wall,
          "handler time lost or duplicated");
    for (unsigned i=0;i<8;++i)
    {
        Dispatch handler;
        if (auto* e=step(Step::walk)) e->removed=true;
    }
    check(!b.active && b.size==8 && b.omitted==2 && b.events.back().removed,
          "burst suppression or dropped dispatch not counted");
    b.size=b.omitted=0;
    {
        Dispatch handler;
        check(b.active && !b.active->removed && !b.active->nested && !b.active->wall,"old event leaked");
    }
    currentFrame=nullptr;
}

void thresholds()
{
    constexpr StallTick limit=100'000'000;
    for (StallTick wall : {StallTick{},limit-1,limit,limit+1,30*limit})
    for (StallTick gap : {StallTick{},limit-1,limit,limit+1,30*limit})
    {
        StallSample s;
        s.start=s.previous=origin;
        s.gap=gap;
        s.change(Phase::other,origin+wall);
        check(s.slow()==(wall>=limit || gap>=limit),"independent 100 ms boundaries");
        check(s.wall()==wall && s.elapsed[index(Phase::other)]==wall,"gap charged to frame");
    }
}

void scopeIsolation()
{
    // Exercise the real RAII guards without depending on clock resolution or
    // how long the OS takes to schedule a worker.
    check(!currentFrame,"unexpected frame at startup");
    { StallScope idle(Phase::display); }
    StallSample s;
    s.start=s.previous=stallNow();
    currentFrame=&s;
    {
        StallScope display(Phase::display);
        {
            StallScope read(Phase::sculptRead);
            check(s.current==Phase::sculptRead,"scope entry");
        }
        bool detached=false;
        std::thread worker([&] {
            StallScope background(Phase::background);
            detached=currentFrame==nullptr;
        });
        worker.join();
        check(detached && !s.calls[index(Phase::background)],"worker charged to display");
        check(s.current==Phase::display,"scope did not restore parent");
    }
    currentFrame=nullptr;
    check(s.current==Phase::other && s.calls[index(Phase::display)]==1 &&
          s.calls[index(Phase::sculptRead)]==1,"scope exit");
}

void burst()
{
    StallCounts counts;
    StallSample s;
    auto frame=[&](StallTick wall, StallTick gap=0) {
        s.gap=gap;
        s.start=s.previous+gap;
        s.previous=s.start+wall;
        return counts.record(s);
    };
    check(frame(100000000) && !frame(100000000),"ordinary trigger throttle");
    check(frame(1000000000) && frame(1500000000) && frame(1,1000000000),"consecutive seconds lost");
    check(!frame(999999999) && frame(100000000),"recovery interval");
    check(counts.frames==7 && counts.triggers==5 && counts.slow==7 && counts.severe==3 &&
          counts.maxWall==1500000000 && counts.maxGap==1000000000,"burst accounting");
}
}

int main()
try
{
    attribution();
    removals();
    thresholds();
    scopeIsolation();
    burst();
    std::cout << "Stall accounting, thresholds and thread isolation passed\n";
    return 0;
}
catch (const std::exception& error)
{
    std::cerr << error.what() << '\n';
    return 1;
}
