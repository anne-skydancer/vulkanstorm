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
class Backing : public Table
{
    const bool mSingle;
    // Bits in allocation order: S depth, L depth, S tint, L tint.
    // A quarantined slab can retain only some of these planes.
    std::vector<uint8_t> mMapped;

public:
    Backing(uint32_t extent, uint32_t square, uint64_t budget, bool directPages = false)
        : Table(extent, square, budget), mSingle(directPages), mMapped(blocks.size()) {}

    bool single() const { return mSingle; }
    bool direct(const Rect& r) const { return single() && outside(r); }

    uint32_t resident() const
    {
        return uint32_t(std::count_if(mMapped.begin(), mMapped.end(), [](uint8_t mask) { return mask != 0; }));
    }

    // Exact 128-wide rows for LLImageGLMemory, including the dense square.
    uint32_t rows(std::size_t plane) const
    {
        const auto count = std::count_if(mMapped.begin(), mMapped.end(),
                                         [plane](uint8_t mask) { return mask & (1u << plane); });
        return base * (base / 128) + uint32_t(count) * slab * (slab / 128);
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
};
}
