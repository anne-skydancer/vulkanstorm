// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llmeshrecords.h"
#include "llmeshslabs.h"
#include "llmeshstore.h"

#include <cstdint>
#include <cstring>

namespace llmeshscene
{
struct FaceBinding
{
    render::mesh::Slice slice{};
    render::slabs::RowSlot placement{};
    render::slabs::RowSlot look{};
    std::uint32_t privateUvPage{};
    std::uint32_t privateUvOffset{};
    std::uint32_t objectSerial{};
    std::uint32_t continuityEpoch{};
    std::uint64_t lookRevision{};
    std::uint8_t  regionSlot{};
    std::uint8_t  stochasticRank{};
    std::uint8_t  tint[4]{255, 255, 255, 255};
    std::uint8_t  glow[4]{0, 0, 0, 0};
    bool          hasPrivateBumpUv{};
    bool          valid{};

    render::mesh_records::OrderRecord makeOrder(std::uint8_t texSlot,
                                                std::uint16_t drawFlags = 0,
                                                std::uint32_t firstSourceTri = 0,
                                                std::uint32_t firstTriInDraw = 0) const noexcept
    {
        render::mesh_records::OrderRecord rec{};
        std::memcpy(rec.tint, tint, 4);
        std::memcpy(rec.glow, glow, 4);
        rec.placementRow = placement.row;
        rec.lookRow = look.row;
        rec.firstVertex = slice.vertex;
        rec.texSlotAndRegion = render::mesh_records::packTexSlotAndRegion(texSlot, regionSlot, drawFlags);
        rec.firstSourceTriangle = firstSourceTri;
        rec.firstTriangleInDraw = firstTriInDraw;
        return rec;
    }

    std::uint64_t motionRevisionKey() const noexcept
    {
        std::uint64_t h = slice.revision ^ (lookRevision * 0x9e3779b97f4a7c15ull);
        h ^= (std::uint64_t(continuityEpoch) << 32) ^ std::uint64_t(objectSerial);
        h ^= (slice.handle.id * 0xbf58476d1ce4e5b9ull);
        return h ? h : 1ull;
    }
};
} // namespace llmeshscene
