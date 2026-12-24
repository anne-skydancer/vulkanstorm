// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llprojectorshadowpool.h"
#include <array>
#include <bit>
#include <vector>

// Virtual addresses live in lamp/face records. A physical slot holds a full
// face including its filter footprint. A slab is the backing-store unit, not
// a sampling unit. No hardware sparse page can straddle two different slabs.
namespace llshadowpages
{
using llprojectorpool::Rect;
constexpr uint32_t interior = 512;
constexpr uint32_t pitch = interior + 2 * llprojectorpool::kCellGuard;
constexpr uint32_t span = 4;
constexpr uint32_t slab = pitch * span;
constexpr uint32_t slots = span * span;
constexpr uint64_t bytes = uint64_t(slab) * slab * 24;
static_assert(slab % 128 == 0 && slots == 16);
using Group = std::array<Rect, 6>;

struct Block
{
    Rect bounds;
    uint16_t used = 0;
    bool resident = false;
    bool quarantined = false;
};

struct Table
{
    uint32_t side, base;
    std::vector<Block> blocks;

    Table(uint32_t extent, uint32_t square, uint64_t budget) : side(extent), base(square)
    {
        const uint64_t fixed = uint64_t(base) * base * 24;
        if (budget <= fixed) return;
        for (uint32_t y = 0; y + slab <= side; y += slab)
            for (uint32_t x = 0; x + slab <= side; x += slab)
                if ((x >= base || y >= base) && blocks.size() < (budget-fixed)/bytes)
                    blocks.push_back({{x,y,slab}});
    }

    bool outside(const Rect& r) const { return r.x >= base || r.y >= base; }

    // One atomic request per cube. Commit all missing backing first. The
    // caller never sees a partial group, even after a driver allocation error.
    template<class Commit>
    bool take(unsigned count, uint32_t guard, Group& out, Commit commit)
    {
        if (!count || count > out.size() || guard > llprojectorpool::kCellGuard) return false;
        unsigned free = 0;
        for (const auto& b : blocks)
            if (b.resident) free += slots - std::popcount(b.used);
        for (auto& b : blocks)
        {
            if (free >= count) break;
            if (b.resident || b.quarantined) continue;
            if (!commit(b.bounds, true)) return false;
            b.resident = true;
            free += slots;
        }
        if (free < count) return false;
        unsigned n = 0;
        for (auto& b : blocks)
        {
            if (!b.resident || b.used == 0xffff) continue;
            for (unsigned i = 0; i < slots; ++i)
            {
                if (b.used & (1u<<i)) continue;
                b.used |= uint16_t(1u<<i);
                out[n++] = {b.bounds.x + (i % span)*pitch, b.bounds.y + (i / span)*pitch, interior+2*guard};
                if (n == count) return true;
            }
        }
        return false;
    }

    bool give(const Rect& r)
    {
        for (auto& b : blocks)
        {
            const uint32_t x = r.x - b.bounds.x, y = r.y - b.bounds.y;
            if (x >= slab || y >= slab || x % pitch || y % pitch) continue;
            const auto bit = uint16_t(1u<<((y/pitch)*span + x/pitch));
            if (!(b.used & bit)) return false;
            b.used &= uint16_t(~bit);
            return true;
        }
        return false;
    }

    template<class Commit>
    void trim(Commit commit)
    {
        for (auto& b : blocks)
        {
            if (b.used || !b.resident) continue;
            // After even one successful unmap it would be unsafe to
            // publish this slab again without a new full commitment.
            b.quarantined = !commit(b.bounds, false);
            b.resident = false;
        }
    }
};
}
