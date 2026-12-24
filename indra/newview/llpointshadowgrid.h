// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llprojectorshadowpool.h"

// The point-light adapter uses one native grid per face. Allocation can
// change twice in an update (a local move followed by a full repack).
// Apply each transition immediately, even if the final width comes back
// to the original one. The old slot may already belong to another light.
namespace llpointgrid
{
inline bool point(const llprojectorpool::CellGrid& grid)
{
    // spot_grid creates six faces only for a point source. This test also
    // works before the first draw, when there is no recorded light pose.
    return grid.gu == 6 && grid.gv == 1;
}

template<class Tile>
bool ready(const Tile& tile)
{
    return tile.placed && tile.drawnFrame && tile.drawn.valid &&
           (!point(tile.grid) || (tile.drawn.isPoint && !tile.lowres &&
                                  tile.drawn.width && tile.drawn.width == tile.rect.size));
}

// A queued fixed change may keep its old picture until service. Once a
// current pose needs the tile, a failed refresh cannot satisfy that pose.
template<class Tile>
bool readyForPose(const Tile& tile)
{
    return ready(tile) && !tile.pending && !tile.lowres;
}

// A receiver can cross a cube seam twice (initial direction and normal
// bias). Never advertise a cube with an absent or incompatible neighbour.
template<class Iter>
bool completeCube(Iter first, Iter end, uint32_t lamp)
{
    if (first == end) return false;
    const auto begin = first;
    auto latest = first;
    for (unsigned face=0; face<6; ++face,++first)
    {
        if (first == end) return false;
        const auto& tile = first->second;
        if (tile.lamp != lamp || tile.cell != face || !point(tile.grid) || !ready(tile)) return false;
        if (tile.drawnFrame > latest->second.drawnFrame) latest = first;
    }
    for (auto it=begin; it!=first; ++it)
        if (llprojectorpool::poseChanged(latest->second.drawnPose,it->second.drawnPose)) return false;
    return true;
}

// Projectors keep their existing resize policy. A point face can move only
// as an exact copy of the complete depth and transmission footprint.
template<class Tile>
bool canMove(const Tile& tile, uint32_t width)
{
    return point(tile.grid) ? ready(tile) && tile.rect.size == width : tile.drawnFrame != 0;
}

template<class Tile>
void invalidate(Tile& tile)
{
    tile.lowres = tile.lowres || tile.drawnFrame != 0;
    tile.drawn.valid = false;
    tile.drawn.width = 0;
    tile.drawnFrame = 0;
    tile.layerRectValid = false;
    // Retain prior occupancy and layerFrame for admission hysteresis
    // and the independent departing-avatar comparison until classify.
}

template<class Tile>
void place(Tile& tile, const llprojectorpool::Rect& destination)
{
    if (point(tile.grid) && !canMove(tile, destination.size)) invalidate(tile);
    tile.rect = destination;
    tile.placed = true;
}

// Call after recording previous occupancy, before selecting budgeted work.
// On a moving point source even an empty neighbouring face must use the
// current pose. Lighting has one transform for the whole cube and discards
// incompatible faces. Only a successful fixed draw may publish this tile.
template<class Tile>
bool beginRepair(Tile& tile, bool refreshPose = false)
{
    if (!tile.placed || !point(tile.grid)) return false;
    const bool native = ready(tile);
    if (native && !refreshPose) return false;
    using llprojectorpool::Cause;
    if (tile.drawnFrame || tile.drawn.valid) invalidate(tile);
    tile.verdictCause = tile.pending ? tile.pendingCause :
                        native ? Cause::Lamp : (tile.lowres ? Cause::Lowres : Cause::New);
    tile.avatarInLayer = false;
    tile.layerFrame = 0;
    tile.layerRect = {};
    tile.layerRectValid = false;
    return true;
}
}
