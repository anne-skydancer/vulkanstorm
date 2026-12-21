// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llprojectorshadowpool.h"
#include <array>

namespace llprojectorgrid
{
using llprojectorpool::Pose;
using llprojectorpool::Rect;
using llprojectorpool::kMaxCells;

// S receives individually budgeted cells. L stays readable at the previous
// complete pose until the final changed cell is ready. Both atlases already
// exist and the proxy avatar pass does not use either as a scratch layer.
template<class Image>
struct Stage
{
    Image target;
    Pose pose;
    bool required = false;
    uint32_t frame = 0;
};

inline bool samePose(const Pose& a, const Pose& b)
{
    return a.region == b.region && a.radius == b.radius && a.fov == b.fov &&
           std::equal(a.pos, a.pos + 3, b.pos) && std::equal(a.scale, a.scale + 3, b.scale) &&
           std::equal(a.rot, a.rot + 4, b.rot);
}

template<class Tile>
bool ready(const Tile& t)
{
    return t.placed && t.drawnFrame && t.drawn.valid &&
           t.drawn.width >= llprojectorpool::kMinTile && t.drawn.width <= t.rect.size &&
           t.lowres == (t.drawn.width < t.rect.size);
}

// Never resample a producer. Its guard and the projection both depend on
// its original size. The unused part of a larger allocation is inaccessible.
template<class Tile>
bool transfer(const Tile& t, Rect& src, Rect& dst)
{
    if (!ready(t) || t.drawn.width > dst.size || src.size != t.rect.size ||
        src.x != t.rect.x || src.y != t.rect.y) return false;
    src.size = dst.size = t.drawn.width;
    return true;
}

template<class Records, class Copy>
void repack(const Records& records, const std::vector<llprojectorpool::Move>& moves, Copy copy)
{
    // L is authoritative. Read all moved producers before writing L to
    // handle arbitrary cycles. Leave untouched S staging cells intact.
    std::vector<Rect> moved;
    moved.reserve(moves.size());
    for (const auto& move : moves)
    {
        Rect src = move.src, dst = move.dst;
        if ((src.x != dst.x || src.y != dst.y) && transfer(records.at(move.key), src, dst))
        {
            copy(true, src, dst);
            moved.push_back(dst);
        }
    }
    for (const Rect& dst : moved) copy(false, dst, dst);
}

template<class Tile>
void place(Tile& t, const Rect& dst)
{
    if (!t.placed || t.rect.x != dst.x || t.rect.y != dst.y || t.rect.size != dst.size)
    {
        t.stage.frame = 0; // the staged image in S no longer belongs to this cell
        t.layerRectValid = false;
        if (!ready(t) || t.drawn.width > dst.size)
        {
            t.drawn.valid = false;
            t.drawnFrame = t.drawn.width = 0;
        }
        t.lowres = t.drawn.valid && t.drawn.width < dst.size;
        t.rect = dst;
        t.placed = true;
        if (t.stage.target.valid && (!t.drawn.valid || t.drawn.width != t.stage.target.width))
            t.stage.required = true;
    }
}

template<class Tile>
using Cells = std::array<Tile*, kMaxCells>;

template<class Tile>
bool complete(const Cells<Tile>& cells)
{
    const auto* ref = cells[0];
    if (!ref || !ready(*ref)) return false;
    for (uint32_t slot = 0; slot < kMaxCells; ++slot)
    {
        const auto* t = cells[slot];
        if (ref->grid.uses(slot) != (t != nullptr)) return false;
        if (t && (!ready(*t) || t->grid != ref->grid || t->lamp != ref->lamp ||
                  !samePose(t->drawnPose, ref->drawnPose))) return false;
    }
    return true;
}

// Only freeze a new pose on a real request. Sub-threshold lamp motion on a
// partial caster edit reuses the published projection, down to its last bit.
template<class Tile, class Capture>
void begin(const Cells<Tile>& cells, Capture capture, uint32_t requested = 0)
{
    auto* ref = cells[0];
    if (!ref) return;
    bool work = false, replace = false;
    uint32_t common = requested;
    for (uint32_t slot = 0; slot < kMaxCells; ++slot)
    {
        auto* t = cells[slot];
        if (ref->grid.uses(slot) != (t != nullptr)) return;
        if (!t) continue;
        if (!t->placed || !t->volumeValid || t->grid != ref->grid || t->lamp != ref->lamp) return;
        replace |= !ready(*t) || t->poseStale || t->lampMoving;
        common = std::min(common, t->rect.size);
        work |= t->pending;
    }
    // Keep an in-flight generation intact across moves and changes of demand.
    // A forced repack can shrink the backing before that generation finishes.
    if (ref->stage.target.valid)
    {
        if (!requested) return;
        uint32_t fit = ref->stage.target.width;
        for (auto* t : cells) if (t) fit = std::min(fit, t->rect.size);
        if (fit < ref->stage.target.width)
        {
            for (auto* t : cells) if (t)
            {
                t->stage.target.width = fit;
                t->stage.required = true;
                t->stage.frame = 0;
            }
        }
        return;
    }
    // A 4x4 grid can take several frames to grow. Do not redraw its first
    // few enlarged cells while their neighbours still have smaller blocks.
    for (auto* t : cells) if (t) work |= t->drawn.width != (common ? common : t->rect.size);
    if (!work && !replace) return;
    replace |= !complete(cells);
    auto target = ref->drawn;
    if (replace && !capture(target)) return;
    for (auto* t : cells)
    {
        if (!t) continue;
        t->stage.target = target;
        t->stage.target.width = common ? common : t->rect.size;
        t->stage.pose = replace ? ref->curPose : ref->drawnPose;
        t->stage.required = replace || t->pending || t->drawn.width != t->stage.target.width;
        t->stage.frame = 0;
    }
}

// A hit on an already staged cell (including a first fill) must not let an
// old caster footprint through at publication. Clean siblings stay staged.
template<class Tile>
void dirty(Tile& t)
{
    if (t.stage.target.valid)
    {
        t.stage.required = true;
        t.stage.frame = 0;
    }
}

template<class Tile, class Copy>
bool publish(const Cells<Tile>& cells, Copy copy)
{
    auto* ref = cells[0];
    if (!ref) return false;
    for (uint32_t slot = 0; slot < kMaxCells; ++slot)
    {
        auto* t = cells[slot];
        if (ref->grid.uses(slot) != (t != nullptr)) return false;
        if (!t) continue;
        if (!t->placed || t->grid != ref->grid || t->lamp != ref->lamp ||
            !t->stage.target.valid || t->stage.target.width > t->rect.size ||
            !samePose(t->stage.pose, ref->stage.pose)) return false;
        if (t->stage.required ? !t->stage.frame :
            (!ready(*t) || !samePose(t->drawnPose, ref->stage.pose))) return false;
    }
    for (auto* t : cells)
    {
        if (!t) continue;
        if (t->stage.required)
        {
            Rect written = t->rect;
            written.size = t->stage.target.width;
            copy(written);
            t->drawn = t->stage.target;
            t->drawnPose = t->stage.pose;
            t->drawnFrame = t->stage.frame;
            t->lowres = t->drawn.width < t->rect.size;
        }
        t->stage = {};
    }
    return true;
}
}
