// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llproxymeshsource.h"
#include "llvoavatar.h"
#include "llavatarappearancedefines.h"
#include "llavatarjointmesh.h"
#include "llpolymesh.h"

namespace llproxymesh
{
namespace body_source
{
inline bool appendJoint(LLJoint* joint, const LLVector3& offset, MeshPart& part)
{
    LLMatrix4a world;
    if (!mesh_source::jointWorld(joint, world)) return false;
    // Apply the pivot in joint space, before the agent-space translation.
    Matrix out;
    std::copy_n(world.getF32ptr(), out.size(), out.begin());
    for (int axis = 0; axis < 3; ++axis)
        for (int component = 0; component < 3; ++component)
            out[12+axis] += out[4*component+axis] * offset.mV[component];
    part.palette.push_back(out);
    return true;
}

struct Bone { LLJoint* joint; LLVector3 pivot; };

// The bones of a part in the order of its weights, each with its pivot.
inline bool bones(LLAvatarJointMesh& joint, LLPolyMesh& mesh, std::vector<Bone>& out)
{
    if (!mesh.hasWeights())
    {
        out.push_back({&joint, LLVector3::zero});
        return true;
    }

    // A null skin entry is the explicit parent of the following joint.
    // LODs share the same render data and morphed streams as the reference.
    const auto& joints = mesh.getReferenceMesh()->mJointRenderData;
    if (joints.empty() || joints.size() > LL_CHARACTER_MAX_JOINTS_PER_MESH) return false;
    for (size_t i = 0; i < joints.size(); ++i)
    {
        auto* entry = joints[i];
        if (!entry || !entry->mWorldMatrix) return false;
        LLSkinJoint* skin = entry->mSkinJoint;
        const bool ancestor = !skin;
        if (ancestor)
        {
            if (i+1 == joints.size() || !joints[i+1] || !joints[i+1]->mSkinJoint) return false;
            skin = joints[i+1]->mSkinJoint;
        }
        LLJoint* bone = skin->mJoint;
        // An extended skeleton can insert several joints before the parent
        // selected by setupJoint. Match the stored transform by identity.
        if (ancestor)
            while (bone && &bone->getXform()->getWorldMatrix() != entry->mWorldMatrix)
                bone = bone->getParent();
        if (!bone || &bone->getXform()->getWorldMatrix() != entry->mWorldMatrix) return false;
        const auto& pivot = ancestor ? skin->mRootToParentJointSkinOffset : skin->mRootToJointSkinOffset;
        out.push_back({bone, pivot});
    }
    return true;
}

inline bool palette(LLAvatarJointMesh& joint, LLPolyMesh& mesh, MeshPart& part)
{
    std::vector<Bone> list;
    if (!bones(joint, mesh, list)) return false;
    for (const auto& bone : list)
        if (!appendJoint(bone.joint, bone.pivot, part)) return false;
    return true;
}
} // namespace body_source
} // namespace llproxymesh
