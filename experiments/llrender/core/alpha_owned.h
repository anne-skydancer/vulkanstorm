// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "alpha_submission.h"

namespace render::alpha_owned
{
using alpha_stream::Id;
using alpha_stream::Word;
using alpha_submission::Command;

enum class Format : Word { unused, float1, float2, float3, float4, color, joints, index };
struct Attribute
{
    Word offset{}, stride{};
    Format format{};
};
struct Mesh
{
    Id revision{};
    Word vertices{}, indices{}, vertexBytes{}, indexBytes{}, mask{}, restoreArray{};
    std::array<Attribute,14> attributes{};
    // Both names refer to one live publication. Never relocate the index
    // stream or replay this descriptor without the originating draw.
    bool valid(const Command& command) const noexcept
    {
        return revision && vertices && indices && vertices!=indices &&
               (mask&1) && (mask>>attributes.size())==0 && vertexBytes && indexBytes &&
               command.count && command.count<=0x7fffffffu && command.count%3==0 &&
               (command.indexBytes==2 || command.indexBytes==4) &&
               (Id(command.firstIndex)+command.count)*command.indexBytes<=indexBytes;
    }
};

struct Palette
{
    Word buffer{}, offset{}, joints{};
    Id display{};
};
}
