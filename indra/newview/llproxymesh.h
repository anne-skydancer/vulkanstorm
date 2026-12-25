// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Mesh values owned by the proxy geometry cache. No borrowed geometry or viewer pointers.
#include "llproxyscene.h"
#include <array>
#include <bit>
#include <memory>
#include <vector>

namespace llproxymesh
{
using Matrix = std::array<float,16>;
struct Vertex
{
    Real3 position{}, normal{};
    std::array<float,2> uv{};
    std::array<Word,4> joints{};
    Real4 weights{1,0,0,0};
};
struct MeshStream
{
    std::vector<Vertex> vertices;
    std::vector<Word> indices;
};
struct MeshPart : MeshStream
{
    Word face = 0;
    std::vector<Matrix> palette;
    std::shared_ptr<const MeshStream> shared;
    const MeshStream& stream() const { return shared ? *shared : static_cast<const MeshStream&>(*this); }
};
inline bool meshFinite(float x)
{
    return (std::bit_cast<Word>(x)&0x7f800000u) != 0x7f800000u;
}
} // namespace llproxymesh
