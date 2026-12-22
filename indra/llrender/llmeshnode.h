// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <span>
#include <vector>

namespace render::mesh_records
{
// Standalone glTF shaders have their own compact, asset-local node palette.
// Its rows are independent placements. The model-to-agent transform, skin
// palette, and current camera belong to the draw, never to these rows.
struct NodePlacement
{
    std::array<float, 12> affine{};

    static NodePlacement fromColumnMajor(const float* m) noexcept
    {
        return {{m[0], m[1], m[2], m[12],
                 m[4], m[5], m[6], m[13],
                 m[8], m[9], m[10], m[14]}};
    }
};
static_assert(sizeof(NodePlacement) == 48);

class NodePlacements
{
    std::vector<NodePlacement> mRows;
    std::size_t mCapacity{};

public:
    bool allocated() const noexcept { return mCapacity != 0; }
    void reset() noexcept { mCapacity = 0; mRows.clear(); }

    // Initialize the entire declared block, including its zero tail. Keep
    // CPU records only for live nodes. A capacity change invalidates the
    // whole block, while shrinking a scene clears its retired node rows.
    template<class Read, class Allocate, class Upload>
    bool publish(std::size_t capacity, std::size_t count, Read read, Allocate allocate, Upload upload)
    {
        if (!capacity || count > capacity) return false;
        if (mCapacity != capacity)
        {
            std::vector<NodePlacement> block(capacity);
            for (std::size_t i = 0; i < count; ++i) block[i] = read(i);
            if (!allocate(std::span<const NodePlacement>(block))) return false;
            mRows.assign(block.begin(), block.begin() + count);
            mCapacity = capacity;
            return true;
        }

        const auto extent = std::max(count, mRows.size());
        mRows.resize(extent);
        std::size_t first = extent, last = 0, spans = 0;
        auto emit = [&] {
            upload(first * sizeof(NodePlacement),
                   std::span<const NodePlacement>(mRows).subspan(first, last - first));
            first = extent;
            ++spans;
        };
        for (std::size_t i = 0; i < extent; ++i)
        {
            const auto next = i < count ? read(i) : NodePlacement{};
            if (std::memcmp(&next, &mRows[i], sizeof(next)) == 0) continue;
            // Keep a fragmented animation to at most 32 copies per asset.
            if (first != extent && i != last && spans < 31) emit();
            if (first == extent) first = i;
            mRows[i] = next;
            last = i + 1;
        }
        if (first != extent) emit();
        mRows.resize(count);
        return true;
    }
};
}
