// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llavatarappearancedefines.h"
#include "llavatarjointmesh.h"
#include "lldrawable.h"
#include "lljoint.h"
#include "llmatrix4a.h"
#include "llpolymesh.h"
#include "llviewerregion.h"
#include "llvoavatar.h"
#include "llvovolume.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <vector>

// The display owner reads the current skeleton once. No material, viewer
// object or vertex stream is copied into the shadow skinning inputs.
namespace llproxy::pose
{
using Matrix = std::array<float, 16>;
struct Vertex
{
    std::array<U32, 4> joints{};
    std::array<float, 4> weights{1.f, 0.f, 0.f, 0.f};
};

inline bool meshFinite(float x)
{
    return (std::bit_cast<U32>(x) & 0x7f800000u) != 0x7f800000u;
}

// LLMatrix4a stores four packed axes. Reading its memory as GL columns
// reverses the written order of the row-vector multiply.
inline bool composeTransform(Matrix& m, const LLMatrix4a& local,
                             const LLMatrix4a& parent)
{
    LLMatrix4a combined;
    matMulUnsafe(local, parent, combined);
    std::copy_n(combined.getF32ptr(), m.size(), m.begin());
    if (!std::all_of(m.begin(), m.end(), meshFinite) || std::abs(m[3]) > 1e-5f ||
        std::abs(m[7]) > 1e-5f || std::abs(m[11]) > 1e-5f || std::abs(m[15]-1.f) > 1e-5f)
        return false;
    m[3] = m[7] = m[11] = 0.f;
    m[15] = 1.f;
    return true;
}

inline bool rigidTransform(const LLVOVolume& volume, const LLDrawable& drawable,
                           Matrix& out)
{
    // Match the transforms used at geometry build and draw submission.
    // Animated children temporarily use force_identity during rebuild,
    // then restore the relative transform before we observe the scene.
    if (drawable.isState(LLDrawable::ANIMATED_CHILD))
    {
        LLMatrix4 scale;
        scale.initAll(volume.isFlexibleFast() ? LLVector3(1.f,1.f,1.f) : drawable.getScale(),
                      LLQuaternion::DEFAULT, LLVector3::zero);
        return composeTransform(out, LLMatrix4a(scale), LLMatrix4a(drawable.getWorldMatrix()));
    }
    if (!drawable.isActive() && !drawable.getRegion()) return false;
    const LLMatrix4& model = drawable.isActive() ? drawable.getRenderMatrix()
                                                 : drawable.getRegion()->mRenderMatrix;
    return composeTransform(out, LLMatrix4a(volume.getRelativeXform()), LLMatrix4a(model));
}

// LLJoint::getWorldMatrix4a() updates dirty joints in the live skeleton.
// For an off-camera skin reconstruct just the dirty chain from its local
// values, following LLXformMatrix's scale-child-offset convention.
inline bool jointWorld(LLJoint* joint, LLMatrix4a& result)
{
    if (!joint) return false;
    if (!(joint->mDirtyFlags & LLJoint::MATRIX_DIRTY))
    {
        result.loadu(joint->getXform()->getWorldMatrix());
        return true;
    }
    std::array<const LLXformMatrix*, LL_CHARACTER_MAX_ANIMATED_JOINTS> chain;
    size_t count = 0;
    auto* node = joint;
    while (node && (node->mDirtyFlags & LLJoint::MATRIX_DIRTY))
    {
        if (count == chain.size()) return false;
        chain[count++] = node->getXform();
        node = node->getParent();
    }
    const LLXform* parent = node ? node->getXform() : nullptr;
    LLVector3 position = parent ? parent->getWorldPosition() : LLVector3::zero;
    LLQuaternion rotation = parent ? parent->getWorldRotation() : LLQuaternion::DEFAULT;
    while (count)
    {
        const auto* local = chain[--count];
        if (local->getParent() != parent) return false;
        LLVector3 offset = local->getPosition();
        if (parent && parent->getScaleChildOffset()) offset.scaleVec(parent->getScale());
        position += offset * rotation;
        rotation = local->getRotation() * rotation;
        parent = local;
    }
    LLMatrix4 matrix;
    matrix.initAll(joint->getXform()->getScale(), rotation, position);
    result.loadu(matrix);
    return true;
}

inline bool unpackInfluences(const LLVector4a& packed, size_t sourceCount, Vertex& vertex)
{
    // Validate against the asset first. Both visible object-skin shaders
    // clamp valid ordinals to the last GPU palette slot after taking fract.
    // Rejecting such a lane here discards an entire fitted face or shell.
    constexpr float last = float(LL_MAX_JOINTS_PER_MESH_OBJECT - 1);
    const auto* lanes = packed.getF32ptr();
    float total = 0.f;
    for (size_t j=0; j<4; ++j)
    {
        if (!meshFinite(lanes[j])) return false;
        const float index = std::floor(lanes[j]);
        const float weight = lanes[j]-index;
        if (weight > 0.f && (index < 0.f || index >= static_cast<float>(sourceCount))) return false;
        vertex.joints[j] = weight > 0.f ? static_cast<U32>(std::min(index, last)) : 0u;
        vertex.weights[j] = weight;
        total += weight;
    }
    if (!(total > 0.f)) return false;
    const float reciprocal = 1.f/total;
    if (!meshFinite(reciprocal)) return false;
    for (auto& weight : vertex.weights) weight *= reciprocal;
    return true;
}

inline bool appendJoint(LLJoint* joint, const LLVector3& offset, std::vector<Matrix>& matrices)
{
    LLMatrix4a world;
    if (!jointWorld(joint, world)) return false;
    // Apply the pivot in joint space, before the agent-space translation.
    Matrix out;
    std::copy_n(world.getF32ptr(), out.size(), out.begin());
    for (int axis = 0; axis < 3; ++axis)
        for (int component = 0; component < 3; ++component)
            out[12+axis] += out[4*component+axis] * offset.mV[component];
    matrices.push_back(out);
    return true;
}

inline bool palette(LLAvatarJointMesh& joint, LLPolyMesh& mesh, std::vector<Matrix>& matrices)
{
    if (!mesh.hasWeights()) return appendJoint(&joint, LLVector3::zero, matrices);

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
        if (!appendJoint(bone, pivot, matrices)) return false;
    }
    return true;
}
} // namespace llproxy::pose
