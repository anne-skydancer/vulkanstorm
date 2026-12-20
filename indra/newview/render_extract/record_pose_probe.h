// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "record_pose.h"

namespace render_extract::records
{
// Signed-out only. Real joint, skin and palette math behind a local actor
// facade so the test cannot register, animate or mutate a viewer avatar.
inline bool poseProbe()
{
    struct Actor
    {
        LLVOAvatar::matrix_palette_cache_t mMatrixPaletteCache;
        LLJoint joint{0};
        unsigned lookups{};
        bool dead{}, built{};
        bool isDead() const { return dead; }
        bool isBuilt() const { return built; }
        LLJoint* getJoint(S32 index) { ++lookups; return index==0 ? &joint : nullptr; }
    } actor;
    LLMeshSkinInfo skin;
    PoseCounts counts;
    auto check=[&](Pose expected,Actor* source,const LLMeshSkinInfo* binding)
    {
        UnitPalettes<Actor> palettes;
        std::vector<std::vector<Matrix>> transforms;
        const auto first=palettes.read(source,binding,transforms);
        if (first.result!=expected || first.reused || first.palette) return false;
        counts.observe(first);
        if (!binding || !source || source->dead || !source->built) return transforms.empty();
        const auto lookups=source->lookups;
        const auto again=palettes.read(source,binding,transforms);
        if (again.result!=expected || !again.reused || again.palette!=first.palette ||
            lookups!=source->lookups || transforms.size()!=1) return false;
        counts.observe(again);
        // Reject partial palettes even when the first joint was valid.
        if (!mesh_source::hasPose(expected)) return transforms.front().empty();
        if (transforms.front().size()!=2) return false;
        const float x=expected==Pose::Cached ? 0.f : 3.f;
        for (const auto& m:transforms.front()) if (m[12]!=x) return false;
        return true;
    };
    if (!check(Pose::NoActor,nullptr,&skin)) return false;
    auto test=[&](Pose expected){ return check(expected,&actor,&skin); };
    actor.dead=true;
    if (!test(Pose::DeadActor)) return false;
    actor.dead=false;
    if (!test(Pose::UnbuiltActor)) return false;
    actor.built=true;
    if (!check(Pose::NoSkin,&actor,nullptr) || !test(Pose::EmptySkin)) return false;
    skin.mJointNames={"root","detail"};
    if (!test(Pose::ShortBinds)) return false;
    skin.mInvBindMatrix.assign(2,LLMatrix4a::identity());
    if (!test(Pose::Uninitialized)) return false;
    skin.mJointNumsInitialized=true;
    if (!test(Pose::ShortNumbers)) return false;
    actor.joint.setPosition(LLVector3(3.f,0.f,0.f));
    const auto dirty=actor.joint.mDirtyFlags;
    const auto updates=LLJoint::sNumUpdates;
    skin.mJointNums={0,-1};
    if (!test(Pose::NegativeNumber)) return false;
    skin.mJointNums[1]=1;
    if (!test(Pose::MissingJoint)) return false;
    skin.mJointNums[1]=0;
    LLXform parent;
    actor.joint.getXform()->setParent(&parent);
    const bool rejected=test(Pose::InvalidChain);
    actor.joint.getXform()->setParent(nullptr);
    if (!rejected) return false;
    skin.mInvBindMatrix[1].getF32ptr()[15]=2.f;
    if (!test(Pose::InvalidTransform)) return false;
    skin.mInvBindMatrix[1].setIdentity();
    auto& cached=actor.mMatrixPaletteCache[skin.mHash];
    cached.mMatrixPalette.assign(2,LLMatrix4a::identity());
    cached.mFrame=gFrameCount-1;
    if (!test(Pose::Reconstructed)) return false;
    cached.mFrame=gFrameCount;
    skin.mJointNumsInitialized=false;
    const auto lookups=actor.lookups;
    if (!test(Pose::Cached) || actor.lookups!=lookups ||
        actor.joint.mDirtyFlags!=dirty || LLJoint::sNumUpdates!=updates) return false;
    return counts.reused==10 && std::count(counts.outcomes.begin(),counts.outcomes.end(),1)==4 &&
        std::count(counts.outcomes.begin(),counts.outcomes.end(),2)==10;
}
}
