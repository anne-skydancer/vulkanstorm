// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "mesh_source.h"

namespace render_extract::records
{
using mesh_source::Pose;

struct PoseRead
{
    Pose result;
    std::size_t palette;
    bool reused{};
};

// This table exists for exactly one walk of one unit. Never carry borrowed
// identities across walks. Members sharing a failed palette must inherit
// its exact failure too, even if a partial set of joints was readable.
template<class Actor>
class UnitPalettes
{
    std::map<std::pair<Actor*,const LLMeshSkinInfo*>,PoseRead> entries;
public:
    PoseRead read(Actor* actor,const LLMeshSkinInfo* skin,std::vector<std::vector<Matrix>>& transforms)
    {
        const auto next=transforms.size();
        if (!actor) return {Pose::NoActor,next};
        if (actor->isDead()) return {Pose::DeadActor,next};
        if (!actor->isBuilt()) return {Pose::UnbuiltActor,next};
        if (!skin) return {Pose::NoSkin,next};

        auto [it,inserted]=entries.try_emplace(std::make_pair(actor,skin));
        auto& cached=it->second;
        if (inserted)
        {
            auto& palette=transforms.emplace_back();
            cached={mesh_source::readPose(*actor,*skin,palette),next};
            if (!mesh_source::hasPose(cached.result)) palette.clear();
        }
        return {cached.result,cached.palette,!inserted};
    }
};

struct PoseCounts
{
    std::array<std::uint64_t,std::size_t(Pose::Count)> outcomes{};
    std::uint64_t reused{};

    void observe(PoseRead visit)
    {
        ++outcomes[std::size_t(visit.result)];
        reused+=visit.reused; // subset, including reused failures
    }

    friend std::ostream& operator<<(std::ostream& out,const PoseCounts& counts)
    {
        constexpr const char* names[]={
            "cache","joints","no_actor","dead","unbuilt","no_skin","empty","bind",
            "uninitialized","short","negative","missing","chain","invalid"
        };
        static_assert(std::size(names)==std::size_t(Pose::Count));
        for (std::size_t i=0;i<std::size(names);++i)
            out << " pose_" << names[i] << '=' << counts.outcomes[i];
        return out << " pose_reused=" << counts.reused;
    }
};
}
