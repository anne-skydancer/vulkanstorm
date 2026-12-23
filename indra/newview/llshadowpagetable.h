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
constexpr uint64_t bytes = uint64_t(slab) * slab * sizeof(float);
static_assert(slab % 128 == 0 && slots == 16);
using Group = std::array<Rect, 6>;

// A cube and its tint handles must finish together. Its six pin keys live
// in the upper half of the 32-bit space. The frame scheduler instead packs
// a 28-bit, display-local index, in a pool separate from projector cells.
struct CubeWork
{
    static constexpr uint32_t pool = 1;
    static constexpr uint32_t all = 0x3fu;
    uint32_t pending = 0;
    uint32_t since = 0;
    bool published = false;
    bool served = false;
    float faceMs = 0.f;

    void invalidate(uint32_t faces, uint32_t frame)
    {
        if (!pending) since = frame;
        pending |= faces;
    }

    void moved(uint32_t frame)
    {
        invalidate(all, frame);
        published = false;
    }

    // A receiver cannot use a partial or displaced cube. Only the first
    // fill or a change of light space can make all six faces unavailable.
    // Caster edits retain the last coherent generation until selected.
    bool needsBase(bool receiver) const
    {
        return receiver && !published && pending == all;
    }

    llprojectorpool::StaticItem request(uint32_t index, uint32_t frame, float distance) const
    {
        llprojectorpool::StaticItem item;
        item.pool = pool;
        item.key = index;
        // A lamp that moves every frame cannot repeatedly jump the cold queue.
        item.never_drawn = !served;
        item.pending = pending != 0;
        item.cam_dist = distance;
        item.age_frames = frame - since;
        item.last_cpu_ms = llprojectorpool::itemCost(faceMs) * float(std::popcount(pending));
        return item;
    }

    uint32_t finish(float ms, llprojectorpool::FrameLedger& ledger)
    {
        const uint32_t faces = std::popcount(pending);
        if (!faces) return 0;
        faceMs = llprojectorpool::smoothedCostMs(faceMs, ms / float(faces));
        ledger.add(ms);
        pending = 0;
        published = served = true;
        return faces;
    }
};

// The deferred receiver lights a sphere of radius 1.5 times the prim
// radius. Rank and visibility must not change its shadow's physical reach.
inline bool reaches(bool resident, float distance, float radius, float reach)
{
    return llprojectorpool::inRange(resident, std::max(0.f, distance - 1.5f * radius), reach);
}

// Hold complete cubes across a temporary exit from the deferred light list.
// The active set always gets first claim on storage. A held cube still
// receives invalidations, but it does not consume any draw budget.
template<class Cubes, class Eligible, class Release>
void retain(Cubes& lamps, uint32_t frame, std::size_t spare, Eligible eligible, Release release)
{
    for (auto it = lamps.begin(); it != lamps.end(); )
    {
        const auto current = it++;
        const auto& cube = current->second;
        if (cube.seen == frame) continue;
        if (spare && cube.published && eligible(cube))
            --spare;
        else
            release(current->first);
    }
}

// Count exactly the lights admitted by renderDeferredLighting, before lamp
// eligibility filtering. Prefer a resident at comparable priority so a pair
// of lamps exchanging rank at the page limit cannot evict each other.
template<class Lights, class Select, class Resident>
auto selectLamps(const Lights& lights, int budget, std::size_t capacity, Select select, Resident resident)
{
    using Light = decltype(select(*lights.begin()));
    struct Candidate { Light light; std::size_t rank; };
    std::vector<Candidate> items;
    const auto margin = std::min<std::size_t>(8,capacity/4);
    if (budget>0 && capacity)
    {
        for (const auto& entry : lights)
        {
            if (budget--<=0) break;
            auto light=select(entry);
            if (light) items.push_back({light,items.size()+(resident(light) ? 0 : margin)});
        }
    }
    if (items.size()>capacity)
    {
        std::stable_sort(items.begin(),items.end(),[](const Candidate& a,const Candidate& b){return a.rank<b.rank;});
        items.resize(capacity);
    }
    std::vector<Light> result;
    result.reserve(items.size());
    for (const auto& item:items) result.push_back(item.light);
    return result;
}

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
        const uint64_t fixed = uint64_t(base) * base * sizeof(float);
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
