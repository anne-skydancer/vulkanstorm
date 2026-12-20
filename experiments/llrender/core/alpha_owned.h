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
    // Element ranges are local to the publication. Relocate them once at
    // issue, after checking the local limits, never in the recorder.
    Id token{};
    Word baseVertex{}, indexOffset{}, pageBytes{}, pageIndexBytes{};
    bool valid(const Command& command) const noexcept
    {
        return revision && vertices && indices && vertices!=indices &&
               (mask&1) && (mask>>attributes.size())==0 && vertexBytes && indexBytes &&
               command.count && command.count<=0x7fffffffu && command.count%3==0 &&
               (command.indexBytes==2 || command.indexBytes==4) &&
               (Id(command.firstIndex)+command.count)*command.indexBytes<=indexBytes &&
               (token ? (baseVertex<=0x7fffffffu && pageBytes && !(indexOffset%command.indexBytes) &&
                         Id(indexOffset)+indexBytes<=pageIndexBytes) : !baseVertex && !indexOffset);
    }
};

struct Draw
{
    Mesh mesh;
    Command command;
    bool sample{};
    bool storagePalette{};
};

struct Palette
{
    Word buffer{}, offset{}, joints{};
    Id display{};
};
}
