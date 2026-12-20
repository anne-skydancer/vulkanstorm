// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "mesh_source.h"
#include "../llmutelist.h"
#include "../llvoavatar.h"
#include "llavatarappearancedefines.h"
#include "llavatarjointmesh.h"
#include "llpolymesh.h"

namespace render_extract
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

inline bool palette(LLAvatarJointMesh& joint, LLPolyMesh& mesh, MeshPart& part)
{
    if (!mesh.hasWeights()) return appendJoint(&joint, LLVector3::zero, part);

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
        if (!appendJoint(bone, pivot, part)) return false;
    }
    return true;
}

inline Word copy(LLAvatarJointMesh& joint, MeshObject& dest, MeshBudget& budget)
{
    auto* mesh = joint.getMesh();
    if (!mesh || !mesh->getSharedData() || !mesh->getCoords() || !mesh->getNormals() ||
        !mesh->getTexCoords() || !mesh->getFaces() || mesh->getNumFaces() <= 0 ||
        !mesh->getNumVertices() || (mesh->hasWeights() && !mesh->getWeights()))
        return MeshMissing;
    auto* reference = mesh->getReferenceMesh();
    const auto count = mesh->getNumVertices();
    if (!reference->getSharedData() || count > reference->getNumVertices()) return MeshInvalid;
    MeshPart part;
    part.face = 0x80000000u | static_cast<Word>(joint.getMeshID());
    if (!palette(joint, *mesh, part)) return MeshNoPose;
    const size_t triangles = static_cast<size_t>(mesh->getNumFaces());
    if (!budget.take(count, triangles*3, part.palette.size())) return MeshLimit;
    part.indices.reserve(triangles*3);
    for (size_t i = 0; i < triangles; ++i)
        for (int index : mesh->getFaces()[i])
        {
            if (index < 0 || static_cast<Word>(index) >= count) return MeshInvalid;
            part.indices.push_back(static_cast<Word>(index));
        }
    part.vertices.resize(count);
    const auto* weights = mesh->hasWeights() ? mesh->getWeights() : nullptr;
    for (Word i = 0; i < count; ++i)
    {
        auto& v = part.vertices[i];
        std::copy_n(mesh->getCoords()[i].getF32ptr(), 3, v.position.begin());
        std::copy_n(mesh->getNormals()[i].getF32ptr(), 3, v.normal.begin());
        std::copy_n(mesh->getTexCoords()[i].mV, 2, v.uv.begin());
        if (weights)
        {
            // Classic avatar weights encode an index plus a linear blend
            // with the next entry. This differs from volume four-weight skinning.
            const float weight = weights[i];
            if (!meshFinite(weight) || weight < 0 || weight >= LL_CHARACTER_MAX_JOINTS_PER_MESH)
                return MeshInvalid;
            const auto first = static_cast<Word>(weight);
            const float blend = weight - static_cast<float>(first);
            const Word next = blend > 0 && first+1 < LL_CHARACTER_MAX_JOINTS_PER_MESH ? first+1 : first;
            if (next >= part.palette.size()) return MeshInvalid;
            v.joints = {first, next, 0, 0};
            v.weights = {1.f-blend, blend, 0.f, 0.f};
        }
    }
    dest.parts.push_back(std::move(part));
    return 0;
}
}

inline void captureBody(LLVOAvatar& avatar, MeshObject& dest, MeshBudget& budget)
{
    using namespace LLAvatarAppearanceDefines;
    auto* root = avatar.getRootJoint();
    if (avatar.isControlAvatar() || !avatar.isBuilt() || !root || avatar.getNumTEs() <= TEX_HAIR_BAKED)
    {
        dest.issues |= MeshMissing;
        return;
    }
    // getOverallAppearance() refreshes the avatar's mute cache. Observe the
    // existing mute list and jellydoll animation state without touching it.
    if (avatar.mIsDummy || !avatar.mJellyAnims.empty() ||
        (!avatar.isSelf() && (!LLMuteList::instanceExists() ||
                              LLMuteList::getInstance()->isMuted(avatar.getID()))))
    {
        dest.issues |= MeshUnsupported;
        return;
    }
    // Discover the LOD collections through the public skeleton hierarchy.
    // Hair and eyes are under skull/eye joints, the other groups under root.
    std::array<LLAvatarJointMesh*, MESH_ID_NUM_INDICES> selected{};
    std::vector<LLJoint*> pending{root};
    for (size_t i = 0; i < pending.size(); ++i)
    {
        auto* node = dynamic_cast<LLAvatarJoint*>(pending[i]);
        if (!node || pending.size()+node->mChildren.size() > 4096)
        {
            dest.issues |= MeshInvalid;
            return;
        }
        pending.insert(pending.end(), node->mChildren.begin(), node->mChildren.end());
        for (auto* mesh : node->mMeshParts)
        {
            if (!mesh || !mesh->getValid()) continue;
            const auto id = mesh->getMeshID();
            if (id < 0 || id >= MESH_ID_NUM_INDICES || selected[id])
            {
                dest.issues |= MeshInvalid;
                return;
            }
            selected[id] = mesh;
            break; // Lower-detail alternatives may also be marked valid.
        }
    }
    const auto add = [&](EMeshIndex id, ETextureIndex baked)
    {
        const auto* group=avatar.getMeshLODGroup(id);
        if (group && group->isMeshVisible() && avatar.isTextureVisible(baked) &&
            (!selected[id] || (selected[id]->isMeshVisible() && !selected[id]->hasFullyTransparentTexture())))
            dest.issues |= selected[id] ? body_source::copy(*selected[id], dest, budget) : MeshMissing;
    };
    add(MESH_ID_HEAD, TEX_HEAD_BAKED);
    add(MESH_ID_UPPER_BODY, TEX_UPPER_BAKED);
    add(MESH_ID_LOWER_BODY, TEX_LOWER_BAKED);
    add(MESH_ID_EYEBALL_LEFT, TEX_EYES_BAKED);
    add(MESH_ID_EYEBALL_RIGHT, TEX_EYES_BAKED);
    add(MESH_ID_EYELASH, TEX_HEAD_BAKED);
    add(MESH_ID_HAIR, TEX_HAIR_BAKED);
    if (avatar.isWearingWearableType(LLWearableType::WT_SKIRT)) add(MESH_ID_SKIRT, TEX_SKIRT_BAKED);
}
}
