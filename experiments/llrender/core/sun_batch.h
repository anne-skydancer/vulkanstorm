// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "mesh_store.h"

namespace render::sun
{
using Matrix=std::array<float,16>;
struct State { Matrix relative, clip; };
static_assert(sizeof(State)==128 && offsetof(State,clip)==64);

// Neither stream aliases viewer memory. The reference has the face writer's
// baked XYZ and rebased indices. The candidate has local LLVolumeFace data.
struct Face
{
    mesh::Key key{};
    State state{};
    std::vector<float> positions, baked;
    std::vector<std::uint16_t> indices, reference;
};
struct Batch
{
    static constexpr unsigned maxFaces=64, maxVertices=12288, maxIndices=49152;
    std::uint64_t display{};
    unsigned cascade{}, width{}, height{};
    std::vector<Face> faces;
};
}
