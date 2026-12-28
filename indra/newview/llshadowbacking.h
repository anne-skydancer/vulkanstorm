// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llshadowpagetable.h"
#include <cstddef>

namespace llshadowpages
{
// The buddy square uses S and L for repacking even when avatar coverage
// lives in its own scratch map. Outside that square the proxy renderer
// can rasterize fixed casters straight into L. Leave the address limit
// and placement order in Table unchanged when saving physical storage.
//
// The buddy square is virtual too: its memory comes in cells, each backed
// in all four planes only while a tile lies in it. A tile is backed before
// anything is copied or drawn into it. Reading a cell that is not backed is
// undefined, so nothing may read outside the placed tiles.
class Backing : public Table
{
public:
    static constexpr uint32_t cell = 512;      // side in texels: 6 MB in the four planes
    static constexpr double keep = 10.;        // seconds a cell stays after its last tile, so that a tile can come back for nothing
    static constexpr unsigned give_back = 2;   // cells released at one time: a release costs the driver time

private:
    struct Cell
    {
        uint8_t planes = 0;     // bits as mMapped
        bool lost = false;      // a plane could not be released: never used again
        double empty = -1.;     // since when no tile lies in it, -1: one does
    };
    std::vector<Cell> mCells;
    uint32_t mAcross;

    const bool mSingle;
    // Bits in allocation order: S depth, L depth, S tint, L tint.
    // A quarantined slab can retain only some of these planes.
    std::vector<uint8_t> mMapped;

public:
    Backing(uint32_t extent, uint32_t square, uint64_t budget, bool directPages = false)
        : Table(extent, square, budget), mCells(std::size_t(square / cell) * (square / cell)), mAcross(square / cell),
          mSingle(directPages), mMapped(blocks.size()) {}

    bool single() const { return mSingle; }
    bool direct(const Rect& r) const { return single() && outside(r); }

    uint32_t resident() const
    {
        return uint32_t(std::count_if(mMapped.begin(), mMapped.end(), [](uint8_t mask) { return mask != 0; }));
    }

    uint32_t cellsBacked() const
    {
        return uint32_t(std::count_if(mCells.begin(), mCells.end(), [](const Cell& c) { return c.planes != 0; }));
    }

    // Backs every cell of the buddy square that the tile touches. False when the driver gave no memory: the tile must
    // not be used then. What this call backed for it is released again.
    template<class Map>
    bool back(const Rect& r, Map map)
    {
        const uint32_t x1 = std::min((r.x + r.size + cell - 1) / cell, mAcross), y1 = std::min((r.y + r.size + cell - 1) / cell, mAcross);
        std::vector<std::size_t> fresh;
        for (uint32_t y = r.y / cell; y < y1; ++y)
            for (uint32_t x = r.x / cell; x < x1; ++x)
            {
                const std::size_t i = std::size_t(y) * mAcross + x;
                Cell& c = mCells[i];
                bool ok = !c.lost;
                if (ok && !c.planes)
                {
                    fresh.push_back(i);
                    for (std::size_t plane = 0; ok && plane < 4; ++plane)
                        if ((ok = map(plane, cellRect(i), true)))
                            c.planes |= uint8_t(1u << plane);
                }
                if (!ok)
                {
                    for (std::size_t f : fresh) release(f, map);
                    return false;
                }
                c.empty = -1.;
            }
        return true;
    }

    // Once a frame, before the frame's tiles are placed: `tiles` calls its argument with the rect of every placed tile
    // of the square. Cells without a tile are released after a while, a few at a time; one is always kept in reserve.
    template<class Tiles, class Map>
    bool settle(Tiles tiles, double now, Map map)
    {
        std::vector<bool> used(mCells.size());
        tiles([&](const Rect& r)
        {
            for (uint32_t y = r.y / cell; y * cell < r.y + r.size && y < mAcross; ++y)
                for (uint32_t x = r.x / cell; x * cell < r.x + r.size && x < mAcross; ++x)
                    used[std::size_t(y) * mAcross + x] = true;
        });
        unsigned spare = 0, released = 0;
        for (std::size_t i = 0; i < mCells.size(); ++i)
        {
            Cell& c = mCells[i];
            if (used[i] || !c.planes || c.lost) { c.empty = -1.; continue; }
            if (c.empty < 0.) c.empty = now;
            if (spare++ == 0 || now - c.empty < keep || released == give_back) continue;
            release(i, map);
            ++released;
        }
        return released != 0;
    }

    // Exact 128-wide rows for LLImageGLMemory, the cells of the square included.
    uint32_t rows(std::size_t plane) const
    {
        const auto count = std::count_if(mMapped.begin(), mMapped.end(),
                                         [plane](uint8_t mask) { return mask & (1u << plane); });
        const auto cells = std::count_if(mCells.begin(), mCells.end(),
                                         [plane](const Cell& c) { return c.planes & (1u << plane); });
        return uint32_t(cells) * cell * (cell / 128) + uint32_t(count) * slab * (slab / 128);
    }

    uint64_t committedBytes() const
    {
        return 128ull * (4ull * (rows(0) + rows(1)) + 8ull * (rows(2) + rows(3)));
    }

    // Callback for Table::take and Table::trim. Publish only after every
    // required plane has been committed. On failure release each successful
    // mapping once and keep any failed release charged until pool teardown.
    template<class Map>
    bool changeSlab(const Rect& r, bool on, Map map)
    {
        auto it = std::find_if(blocks.begin(), blocks.end(), [&](const Block& b) { return b.bounds == r; });
        if (it == blocks.end() || it->used || it->quarantined) return false;
        auto& mask = mMapped[std::size_t(it - blocks.begin())];
        const unsigned required = direct(r) ? 0b1010u : 0b1111u;
        if (on)
        {
            if (mask) return false;
            for (std::size_t i = 0; i < 4; ++i)
            {
                if (!(required & (1u << i))) continue;
                if (!map(i, r, true)) break;
                mask |= uint8_t(1u << i);
            }
            if (mask == required) return true;
        }
        else if (mask != required) return false;

        for (std::size_t i = 0; i < 4; ++i)
            if ((mask & (1u << i)) && map(i, r, false))
                mask &= uint8_t(~(1u << i));
        if (mask) it->quarantined = true;
        return !on && !mask;
    }

private:
    Rect cellRect(std::size_t i) const { return { uint32_t(i % mAcross) * cell, uint32_t(i / mAcross) * cell, cell }; }

    template<class Map>
    void release(std::size_t i, Map map)
    {
        Cell& c = mCells[i];
        for (std::size_t plane = 0; plane < 4; ++plane)
            if ((c.planes & (1u << plane)) && map(plane, cellRect(i), false))
                c.planes &= uint8_t(~(1u << plane));
        c.lost = c.planes != 0;
        c.empty = -1.;
    }
};
}
