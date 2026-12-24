// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llpointshadowgrid.h"

// The proxy viewer reads fixed shadows directly. A larger allocation can
// hold the original guarded image at its lower left until the normal budget
// pays for a finer render. No depth or transmission texel changes rays.
namespace llprojectorgrid
{
struct Policy
{
    bool proxy;

    template<class Tile>
    bool applies(const Tile& t) const
    {
        return proxy && !llpointgrid::point(t.grid);
    }

    template<class Tile>
    bool ready(const Tile& t) const
    {
        if (!llpointgrid::ready(t)) return false;
        if (!applies(t)) return true;
        const auto n = t.drawn.width;
        return !t.drawn.isPoint && n >= llprojectorpool::kMinTile && n <= t.rect.size &&
               t.lowres == (n < t.rect.size);
    }

    // At publication the caller has checked ready(). During classification
    // cover the wider guard of the retained image, including pending edits.
    template<class Tile>
    uint32_t width(const Tile& t) const
    {
        return applies(t) && ready(t) ? t.drawn.width : t.rect.size;
    }

    template<class Tile>
    bool canMove(const Tile& t, uint32_t size) const
    {
        if (!applies(t)) return llpointgrid::canMove(t,size);
        return ready(t) && t.drawn.width <= size;
    }

    // Called only for accepted moves. Both atlas channels share this exact
    // footprint, including when a previous growth is still awaiting a draw.
    template<class Tile>
    llprojectorpool::Move transfer(const Tile& t, llprojectorpool::Move move) const
    {
        if (applies(t))
        {
            move.src.size = move.dst.size = t.drawn.width;
            move.copy = true;
        }
        return move;
    }

    template<class Tile>
    void place(Tile& t, const llprojectorpool::Rect& dest) const
    {
        if (applies(t))
        {
            if (canMove(t,dest.size)) t.lowres = t.drawn.width < dest.size;
            else llpointgrid::invalidate(t);
            t.layerRectValid = false;
        }
        llpointgrid::place(t,dest);
    }

    // An undersized destination lost its producer at placement, even if a
    // second plan restored the size. Keep the retry flag until a valid fill.
    // A cold lamp with no previous image still uses ordinary first fill.
    template<class Tile>
    bool requireRepair(Tile& t) const
    {
        if (!applies(t) || !t.placed || ready(t) ||
            !(t.lowres || t.drawnFrame || t.drawn.valid)) return false;
        llpointgrid::invalidate(t);
        t.lowres = true;
        return true;
    }

    // Only the registered sides are required. Rectangular projectors can
    // have just the horizontal or vertical pair alongside the front face.
    template<class Tile, class Cells>
    bool complete(const Tile& ref, const Cells& cells, uint32_t required) const
    {
        if (!applies(ref)) return true;
        if (ref.grid.cells())
        {
            if (required != 0b00111 && required != 0b11001 && required != 0b11111) return false;
        }
        else if (required != 1u) return false;
        for (uint32_t i = 0; i < 5; ++i)
        {
            if (!(required & (1u << i))) continue;
            const auto* t = cells[i];
            if (!t || !ready(*t) || llprojectorpool::poseChanged(ref.drawnPose,t->drawnPose))
                return false;
        }
        return true;
    }
};
}
