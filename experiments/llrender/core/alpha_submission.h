// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "alpha_stream.h"

namespace render::alpha_submission
{
using alpha_stream::Id;
using alpha_stream::Word;
using alpha_stream::Stage;

// Synchronous submission only. Buffer names, programs and poses are borrowed
// at the draw site. Nothing in this packet grants a lease for a later replay.
struct Source
{
    Word vertices{}, indices{}, vertexCount{}, indexCount{}, indexCapacityBytes{}, elementBytes{};
    Word program{}, requiredAttributes{}, poseFrame{};
};

enum class Decline { none, state, range, pose, binding };

struct Command
{
    Word firstIndex{}, count{}, indexBytes{};
    Id byteOffset() const noexcept { return Id(firstIndex)*indexBytes; }
};

// Bindings for subsequent passes are deliberately unknown here. The stream
// recorder separately checks the three passes agree before publication.
inline Decline prepare(Command& out, Stage phase, const alpha_stream::Draw& draw, const Source& source,
                       Word program, const std::vector<alpha_stream::Texture>& maps) noexcept
{
    using namespace alpha_stream;
    out={};
    const auto& s=draw.state;
    if (phase>Stage::accumulation || s.particle || s.customBlend ||
        !program || program!=source.program || !source.requiredAttributes ||
        (source.requiredAttributes & ~s.attributes) || !s.vertices || !s.indices ||
        s.vertices!=source.vertices || s.indices!=source.indices) return Decline::state;
    if ((s.indexBytes!=2 && s.indexBytes!=4) || s.indexBytes!=source.elementBytes ||
        draw.start>draw.end || draw.end>=source.vertexCount || !draw.count || draw.count%3 ||
        draw.count>0x7fffffffu || draw.firstIndex>source.indexCount ||
        draw.count>source.indexCount-draw.firstIndex ||
        (Id(draw.firstIndex)+draw.count)*s.indexBytes>source.indexCapacityBytes) return Decline::range;
    if (s.rigged && (!s.poseKnown || s.poseFrame!=source.poseFrame)) return Decline::pose;
    if (maps.empty() || maps.front().role!=Map::base) return Decline::binding;
    bool base=false;
    for (const auto& map:maps)
    {
        const auto& b=map.bindings[Word(phase)];
        if (map.indexedGap)
        {
            if (!map.skipped(b)) return Decline::binding;
            continue;
        }
        if (b.route==Route::unused && map.role!=Map::base) continue;
        if (!b.name || b.route==Route::unresolved || b.route==Route::unused) return Decline::binding;
        base |= map.role==Map::base;
    }
    if (!base) return Decline::binding;
    out={draw.firstIndex,draw.count,s.indexBytes};
    return Decline::none;
}
}
