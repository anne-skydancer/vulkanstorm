// SPDX-License-Identifier: GPL-3.0-or-later
// Renderer-free exercise of the viewer's transition rules and buddy planner.
// g++ -std=c++20 -Wall -Wextra -Werror -O2 point_grid_test.cpp -o point_grid_test
#include "../../../indra/newview/llpointshadowgrid.h"
#include <array>
#include <cstdlib>
#include <iostream>

namespace
{
using namespace llprojectorpool;
using namespace llpointgrid;

void check(bool value, int line)
{
    if (!value)
    {
        std::cerr << "Point shadow grid failure on line " << line << '\n';
        std::exit(1);
    }
}
#define REQUIRE(test) check((test), __LINE__)

struct Tile
{
    CellGrid grid{6,1};
    Rect rect{};
    bool placed = false;
    struct { bool valid = false, isPoint = false; uint32_t width = 0; } drawn;
    uint32_t drawnFrame = 0, layerFrame = 0;
    bool lowres = false, pending = false;
    Cause verdictCause = Cause::Other, pendingCause = Cause::Edit;
    TexelRect layerRect;
    bool avatarInLayer = false, layerRectValid = false;
};

// Simulate reaching the publication site after rendering S and copying
// depth and transmission into L. A failed submission never reaches here.
void finish(Tile& t)
{
    t.drawn = {true, point(t.grid), t.rect.size};
    t.drawnFrame = 42;
    t.pending = t.lowres = false;
    REQUIRE(ready(t));
    REQUIRE(readyForPose(t));
    REQUIRE(!beginRepair(t));
}

void transitions()
{
    for (uint32_t faces : {1u,5u,6u})
    {
        Tile t;
        t.grid.gu=faces;
        place(t,{0,0,256});
        finish(t);
        t.pending=true;
        REQUIRE(ready(t) && !readyForPose(t));
        t.pending=false;
        t.lowres=true;
        REQUIRE(!readyForPose(t));
        finish(t);
    }
    for (uint32_t src : {64u,128u,256u,512u})
    for (uint32_t dst : {64u,128u,256u,512u})
    for (bool dirty : {false,true})
    {
        Tile t;
        REQUIRE(!ready(t) && !beginRepair(t));
        place(t, {0,0,src});
        REQUIRE(!ready(t) && beginRepair(t) && t.verdictCause == Cause::New);
        finish(t);
        t.avatarInLayer = t.layerRectValid = true;
        t.layerRect = wholeTileRect(src);
        t.layerFrame = 44;
        t.pending = dirty;
        REQUIRE(canMove(t,dst) == (src == dst));
        place(t, {512,0,dst});
        REQUIRE(t.avatarInLayer && t.layerFrame == 44); // admission and departure accounting
        if (src == dst)
        {
            REQUIRE(ready(t) && !beginRepair(t) && t.pending == dirty);
            continue;
        }
        REQUIRE(!ready(t) && !t.drawn.valid && !t.drawnFrame && !t.layerRectValid);
        REQUIRE(beginRepair(t) && !t.avatarInLayer && !t.layerFrame && t.layerRect.empty());
        REQUIRE(t.verdictCause == (dirty ? Cause::Edit : Cause::Lowres));
        // No successful fill. A second layout, even back to the original
        // width, cannot resurrect the displaced image or the old avatar.
        REQUIRE(!canMove(t,src) && !canMove(t,dst));
        place(t, {0,0,src});
        REQUIRE(!ready(t) && beginRepair(t) && t.pending == dirty);
        finish(t);
        ++t.drawn.width;
        REQUIRE(!ready(t) && !canMove(t,src)); // metadata mismatch
        REQUIRE(beginRepair(t) && !t.drawnFrame && !t.drawn.valid);
    }
}

void movingLamp()
{
    // Only one face has an avatar. The other five would previously stay
    // budgeted and become incompatible with the new lookup transform.
    for (unsigned occupied=0;occupied<6;++occupied)
    {
        std::array<Tile,6> faces{};
        std::array<Pose,6> drawn{};
        Pose next;
        next.pos[1]=0.002f;
        unsigned repaired=0;
        for (unsigned i=0;i<faces.size();++i)
        {
            auto& t=faces[i];
            place(t,{128*i,0,128});
            finish(t);
            t.avatarInLayer=i==occupied;
            t.layerFrame=t.avatarInLayer ? 42u : 0u;
            REQUIRE(beginRepair(t,poseChanged(drawn[i],next)));
            REQUIRE(t.verdictCause==Cause::Lamp && !ready(t) && !t.avatarInLayer && !t.layerFrame);
            if (i==(occupied+1)%6)
            {
                // A failed draw stays unavailable and retries on a static frame.
                REQUIRE(!canMove(t,128) && beginRepair(t,false) && !ready(t));
            }
            finish(t);
            drawn[i]=next;
            repaired |= 1u<<i;
            REQUIRE(!beginRepair(t,poseChanged(drawn[i],next)));
        }
        REQUIRE(repaired==63);
        for (const auto& pose:drawn) REQUIRE(!poseChanged(pose,drawn[occupied]));
    }
    Tile projector;
    projector.grid={5,1};
    place(projector,{0,0,128});
    finish(projector);
    REQUIRE(!beginRepair(projector,true) && ready(projector));
}

void repack()
{
    // One point lamp plus narrow and wide projector controls. One face is
    // new and one has already grown in place before the repack.
    std::array<Tile,8> tiles{};
    tiles[6].grid = {1,1};
    tiles[7].grid = {5,1};
    BuddyAtlas old(1024);
    const uint32_t before[] = {64,256,128,64,256,0,64,256};
    const uint32_t after[] = {256,64,128,64,256,64,256,64};
    std::vector<LayoutRequest> requests;
    for (uint32_t i=0; i<tiles.size(); ++i)
    {
        Tile& t=tiles[i];
        Rect slot;
        if (before[i])
        {
            REQUIRE(old.alloc(before[i],slot));
            place(t,slot);
            finish(t);
        }
        if (i==3)
        {
            REQUIRE(old.alloc(128,slot) && !canMove(t,128));
            old.free(t.rect);
            place(t,slot);
        }
        requests.push_back({i,after[i],t.placed,t.rect,canMove(t,after[i])});
    }
    const auto failed=planRepack(requests,128);
    REQUIRE(!failed.ok && failed.moves.empty() && ready(tiles[0]));
    const auto plan=planRepack(requests,1024);
    REQUIRE(plan.ok && plan.moves.size()==4);
    for (const auto& move : plan.moves)
    {
        if (move.key<6) REQUIRE(move.copy && (move.key==2 || move.key==4));
        else REQUIRE(!move.copy); // only projectors retain their resize blit
    }
    unsigned repaired=0;
    for (uint32_t i=0; i<tiles.size(); ++i)
    {
        Tile& t=tiles[i];
        if (i>=6) t.lowres=true; // existing projector blit
        place(t,plan.placed[i]);
        if (beginRepair(t))
        {
            REQUIRE(!ready(t));
            repaired |= 1u<<i;
            finish(t);
        }
        REQUIRE(ready(t));
    }
    REQUIRE(repaired==0b101011);
}
}

int main()
{
    transitions();
    movingLamp();
    repack();
    std::cout << "Point shadow grid transitions, six moving faces, retry and mixed repack passed\n";
}
