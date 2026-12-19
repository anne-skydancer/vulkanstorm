// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++20 -Wall -Wextra -Werror -O2 projector_group_test.cpp -o projector_group_test
#include "../../../indra/newview/llprojectorgroup.h"
#include <bit>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <numbers>

namespace
{
using namespace llprojectorpool;
using llprojectorgroup::finish;
constexpr unsigned horizontal = 0b00111, vertical = 0b11001, full = 0b11111;

void check(bool value, int line)
{
    if (!value)
    {
        std::cerr << "Projector group failure on line " << line << '\n';
        std::exit(1);
    }
}
#define REQUIRE(test) check((test), __LINE__)

struct Tile
{
    unsigned lamp = 0, cell = 0;
    CellGrid grid{5,1};
    Rect rect{0,0,256};
    bool placed = true, volumeValid = true, lowres = false, pending = false;
    struct { bool valid = false, isPoint = false; unsigned width = 0; } drawn;
    unsigned drawnFrame = 0;
    Pose curPose, drawnPose;
};
using Records = std::map<unsigned,Tile>;

void add(Records& records, unsigned lamp, unsigned mask, int columns = 5)
{
    for (unsigned i = 0; i < 6; ++i)
    {
        if (!(mask & (1u << i))) continue;
        auto& t = records[(lamp << 4) | i];
        t.lamp = lamp;
        t.cell = i;
        t.grid.gu = columns;
    }
}

void publish(Tile& t, unsigned frame)
{
    REQUIRE(t.placed && t.volumeValid);
    t.drawn = {true,llpointgrid::point(t.grid),t.rect.size};
    t.drawnPose = t.curPose;
    t.drawnFrame = frame;
    t.pending = t.lowres = false;
}

// Independently reproduce setupLight's newest-ready transform and cell mask.
unsigned submitted(const Records& records, unsigned lamp)
{
    const Tile* ref = nullptr;
    for (const auto& [key,t] : records)
        if (t.lamp == lamp && llpointgrid::ready(t) && (!ref || t.drawnFrame > ref->drawnFrame))
            ref = &t;
    unsigned mask = 0;
    for (const auto& [key,t] : records)
        if (ref && t.lamp == lamp && llpointgrid::ready(t) && !poseChanged(ref->drawnPose,t.drawnPose))
            mask |= 1u << t.cell;
    return mask;
}

void coldAndPartial()
{
    for (unsigned mask : {horizontal,vertical,full})
    for (unsigned served = 0; served <= mask; ++served)
    {
        if (served & ~mask) continue;
        Records records;
        add(records,8,mask);
        for (auto& [key,t] : records)
            if (served & (1u << t.cell)) publish(t,1);
        unsigned repaired = 0;
        const auto s = finish(records,[&](Tile& t) {
            REQUIRE(!(repaired & (1u << t.cell)));
            repaired |= 1u << t.cell;
            publish(t,1);
        });
        REQUIRE(s.active == unsigned(served != 0) && s.deferred == unsigned(!served));
        REQUIRE(s.partial == unsigned(served && served != mask) && !s.incomplete);
        REQUIRE(repaired == (served ? mask ^ served : 0));
        REQUIRE(s.repairs == unsigned(std::popcount(repaired)));
        REQUIRE(submitted(records,8) == (served ? mask : 0));
    }
}

void mixedAndDeparting()
{
    Records records;
    add(records,1,1,1);         // narrow
    add(records,2,full);
    add(records,3,63,6);        // point
    add(records,4,horizontal);
    add(records,5,vertical);    // cold
    for (auto& [key,t] : records)
    {
        if (t.lamp == 5) continue;
        publish(t,1);
        t.curPose.pos[0] = .01f;
    }
    // The first beam loses its X sides. The other gains Y sides. A departing
    // caster's front was serviced, with no budget left for any other picks.
    records.erase(0x21);
    records.erase(0x22);
    add(records,4,0b11000);
    records.at(0x43).curPose = records.at(0x44).curPose = records.at(0x40).curPose;
    publish(records.at(0x20),2);
    const auto s = finish(records,[](Tile& t) {
        REQUIRE(t.lamp == 2 || t.lamp == 4);
        publish(t,2);
    });
    REQUIRE(s.active == 2 && s.partial == 2 && s.deferred == 1 && s.repairs == 7 && !s.incomplete);
    REQUIRE(submitted(records,2) == vertical && submitted(records,4) == full);
    for (const auto& [key,t] : records)
    {
        if (t.lamp == 1 || t.lamp == 3) REQUIRE(t.drawnFrame == 1);
        if (t.lamp == 5) REQUIRE(!t.drawnFrame);
        if (t.lamp == 2 || t.lamp == 4) REQUIRE(t.drawnFrame == 2 && !poseChanged(t.drawnPose,t.curPose));
    }
    records.at(0x23).lowres = true;
    records.at(0x44).pending = true;
    const auto stable = finish(records,[](Tile&) { REQUIRE(false); });
    REQUIRE(!stable.partial && !stable.incomplete && !stable.repairs);
    REQUIRE(records.at(0x23).lowres && records.at(0x44).pending);
}

void failureAndRetry()
{
    Records records;
    add(records,1,full);
    for (auto& [key,t] : records)
    {
        publish(t,1);
        t.curPose.pos[2] = .002f;
    }
    publish(records.at(0x10),2);
    records.at(0x11).placed = false;
    records.at(0x12).volumeValid = false;
    records.at(0x13).drawn.valid = false;
    const auto failed = finish(records,[](Tile& t) {
        REQUIRE(t.cell == 3 || t.cell == 4);
        if (t.cell == 3) publish(t,2); // face 4 retains its stale, still valid draw
    });
    REQUIRE(failed.repairs == 2 && failed.incomplete == 1 && failed.partial == 1);
    REQUIRE(submitted(records,1) == 0b01001);
    records.at(0x11).placed = records.at(0x12).volumeValid = true;
    const auto retry = finish(records,[](Tile& t) { publish(t,3); });
    REQUIRE(retry.repairs == 3 && !retry.incomplete && submitted(records,1) == full);
    // Keep unavailable faces separate from callback failures in the counts.
    records.at(0x10).placed = false;
    const auto unplaced = finish(records,[](Tile&) { REQUIRE(false); });
    REQUIRE(unplaced.partial == 1 && unplaced.incomplete == 1 && !unplaced.repairs);
}

void tolerance()
{
    Records records;
    add(records,2,horizontal);
    for (auto& [key,t] : records) publish(t,1);
    auto& left = records.at(0x21);
    auto& right = records.at(0x22);
    left.drawnFrame = right.drawnFrame = 2;
    left.drawnPose.rot[1] = -.000075f;
    right.drawnPose.rot[1] = .000075f;
    REQUIRE(!poseChanged(left.drawnPose,left.curPose) && !poseChanged(right.drawnPose,right.curPose));
    REQUIRE(submitted(records,2) == 0b011); // first on tie, pair exceeds tolerance
    const auto s = finish(records,[](Tile& t) { REQUIRE(t.cell == 2); publish(t,3); });
    REQUIRE(s.partial == 1 && s.repairs == 1 && !s.incomplete && submitted(records,2) == horizontal);
    // A coherent old lamp still needs all three faces if no new pose was picked.
    for (auto& [key,t] : records) t.curPose.pos[0] = .002f;
    const auto exhausted = finish(records,[](Tile& t) { publish(t,4); });
    REQUIRE(!exhausted.partial && exhausted.repairs == 3 && !exhausted.incomplete);
}

void rotate(unsigned served)
{
    Records records;
    add(records,1,horizontal);
    unsigned samples = 0, leaks = 0, corrected = 0, repairs = 0;
    constexpr double rad = std::numbers::pi / 180.;
    for (unsigned frame = 1; frame <= 40; ++frame)
    {
        // Fixed aperture and origin, angular motion about +Y. The front/right
        // boundary crosses a stationary strip of 21 receivers on the wall.
        const double angle = (34.75 + .5*frame)*rad;
        Pose pose;
        pose.rot[1] = float(std::sin(angle/2));
        pose.rot[3] = float(std::cos(angle/2));
        pose.fov = 1.1f;
        pose.radius = 9.f;
        pose.scale[0] = 3.f;
        const double near = .5/std::tan(.5*pose.fov);
        pose.scale[2] = float(2*near); // keep the projection origin at the prim centre
        for (auto& [key,t] : records) t.curPose = pose;
        publish(records.at(0x10 | served),frame);
        const unsigned before = submitted(records,1);
        REQUIRE(before == (1u << served));
        const auto s = finish(records,[&](Tile& t) { publish(t,frame); });
        const unsigned after = submitted(records,1);
        REQUIRE(s.partial == 1 && s.repairs == 2 && !s.incomplete && after == horizontal);
        repairs += s.repairs;
        for (int i = -10; i <= 10; ++i)
        {
            // Lamp at zero. Ray to (x,0,-4) intersects an opaque square at
            // Z=-2, |X|,|Y| <= 1. All rays are inside the projected image.
            const double x = 4*std::tan(.5*i*rad);
            REQUIRE(std::abs(x/2) < 1.);
            const double side = std::cos(angle)*x + 4*std::sin(angle);
            const double front = 4*std::cos(angle) - std::sin(angle)*x;
            REQUIRE(front/2 > near+.01 && std::hypot(x,4.) < 1.5*pose.radius);
            REQUIRE(side > 0 && side < front*3*std::tan(.5*pose.fov));
            const unsigned face = side > front ? 1u : 0u;
            // For a fully blocked ray only an absent face returns visibility 1.
            leaks += !(before & (1u << face));
            corrected += !(after & (1u << face));
            ++samples;
        }
    }
    REQUIRE(samples == 840 && leaks == 420 && !corrected && repairs == 80);
    std::cout << (served ? "Right" : "Front") << " only, front/right visibility "
              << (served ? "1/0" : "0/1") << " -> 0/0, leaked blocked rays "
              << leaks << '/' << samples << " -> " << corrected << '/' << samples
              << ", " << repairs << " extra face draws over 40 frames\n";
}
}

int main()
{
    coldAndPartial();
    mixedAndDeparting();
    failureAndRetry();
    tolerance();
    rotate(0);
    rotate(1);
}
