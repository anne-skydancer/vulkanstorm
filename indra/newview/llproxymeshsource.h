// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llproxymesh.h"
#include "lldrawable.h"
#include "llface.h"
#include "llviewerregion.h"
#include "llvoavatar.h"
#include "llvovolume.h"
#include "lljoint.h"
#include "llmatrix4a.h"
#include "llvolume.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace llproxymesh
{
namespace mesh_source
{
// LLMatrix4a stores four packed axes. Reading its memory as GL columns
// reverses the written order of the row-vector multiply.
inline bool appendTransform(std::vector<Matrix>& palette, const LLMatrix4a& local,
                            const LLMatrix4a& parent)
{
    LLMatrix4a combined;
    matMulUnsafe(local, parent, combined);
    Matrix m;
    std::copy_n(combined.getF32ptr(), m.size(), m.begin());
    if (!std::all_of(m.begin(), m.end(), meshFinite) || std::abs(m[3]) > 1e-5f ||
        std::abs(m[7]) > 1e-5f || std::abs(m[11]) > 1e-5f || std::abs(m[15]-1.f) > 1e-5f)
        return false;
    m[3] = m[7] = m[11] = 0.f;
    m[15] = 1.f;
    palette.push_back(m);
    return true;
}

inline bool rigidTransform(const LLVOVolume& volume, const LLDrawable& drawable,
                           std::vector<Matrix>& palette)
{
    // Match the transforms used at geometry build and draw submission.
    // Animated children temporarily use force_identity during rebuild,
    // then restore the relative transform before we observe the scene.
    if (drawable.isState(LLDrawable::ANIMATED_CHILD))
    {
        LLMatrix4 scale;
        scale.initAll(volume.isFlexibleFast() ? LLVector3(1.f,1.f,1.f) : drawable.getScale(),
                      LLQuaternion::DEFAULT, LLVector3::zero);
        return appendTransform(palette, LLMatrix4a(scale), LLMatrix4a(drawable.getWorldMatrix()));
    }
    if (!drawable.isActive() && !drawable.getRegion()) return false;
    const LLMatrix4& model = drawable.isActive() ? drawable.getRenderMatrix()
                                                 : drawable.getRegion()->mRenderMatrix;
    return appendTransform(palette, LLMatrix4a(volume.getRelativeXform()), LLMatrix4a(model));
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
        vertex.joints[j] = weight > 0.f ? static_cast<Word>(std::min(index, last)) : 0u;
        vertex.weights[j] = weight;
        total += weight;
    }
    if (!(total > 0.f)) return false;
    const float reciprocal = 1.f/total;
    if (!meshFinite(reciprocal)) return false;
    for (auto& weight : vertex.weights) weight *= reciprocal;
    return true;
}
} // namespace mesh_source
} // namespace llproxymesh
