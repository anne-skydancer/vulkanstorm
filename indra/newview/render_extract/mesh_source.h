// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "mesh_packet.h"
#include "../lldrawable.h"
#include "../llface.h"
#include "../llviewerregion.h"
#include "../llvoavatar.h"
#include "../llvovolume.h"
#include "lljoint.h"
#include "llmatrix4a.h"
#include "llvolume.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace render_extract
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

// One outcome for each rigged member. The display reader checks actor
// and skin availability first. Keep skinTransforms' boolean interface
// for the mesh capture and proxy, which already gate their own actors.
enum class Pose : unsigned char
{
    Cached, Reconstructed, NoActor, DeadActor, UnbuiltActor, NoSkin,
    EmptySkin, ShortBinds, Uninitialized, ShortNumbers, NegativeNumber,
    MissingJoint, InvalidChain, InvalidTransform, Count
};

inline bool hasPose(Pose p) { return p==Pose::Cached || p==Pose::Reconstructed; }

template<class Actor>
inline Pose readPose(Actor& avatar, const LLMeshSkinInfo& skin, std::vector<Matrix>& palette)
{
    const size_t count = std::min<size_t>(skin.mJointNames.size(), LL_MAX_JOINTS_PER_MESH_OBJECT);
    if (!count) return Pose::EmptySkin;
    if (skin.mInvBindMatrix.size() < count) return Pose::ShortBinds;
    const auto& cache = avatar.mMatrixPaletteCache;
    const auto found = cache.find(skin.mHash);
    const bool current = found != cache.end() && found->second.mFrame == gFrameCount &&
                         found->second.mMatrixPalette.size() == count;
    if (!current && !skin.mJointNumsInitialized) return Pose::Uninitialized;
    if (!current && skin.mJointNums.size() < count) return Pose::ShortNumbers;
    palette.reserve(count);
    for (size_t j=0; j<count; ++j)
    {
        LLMatrix4a pose;
        if (current)
            pose = found->second.mMatrixPalette[j];
        else
        {
            // Numeric lookup reads the skeleton. Name lookup and palette
            // initialization both change viewer state and are avoided.
            LLMatrix4a world;
            if (skin.mJointNums[j] < 0) return Pose::NegativeNumber;
            auto* joint = avatar.getJoint(skin.mJointNums[j]);
            if (!joint) return Pose::MissingJoint;
            if (!jointWorld(joint, world)) return Pose::InvalidChain;
            matMulUnsafe(skin.mInvBindMatrix[j], world, pose);
        }
        if (!appendTransform(palette, skin.mBindShapeMatrix, pose)) return Pose::InvalidTransform;
    }
    return current ? Pose::Cached : Pose::Reconstructed;
}

inline bool skinTransforms(LLVOAvatar& avatar, const LLMeshSkinInfo& skin,
                           std::vector<Matrix>& palette)
{
    return hasPose(readPose(avatar,skin,palette));
}

inline bool unpackInfluences(const LLVector4a& packed, size_t count, Vertex& vertex)
{
    const auto* lanes = packed.getF32ptr();
    float total = 0.f;
    for (size_t j=0; j<4; ++j)
    {
        if (!meshFinite(lanes[j])) return false;
        const float index = std::floor(lanes[j]);
        const float weight = lanes[j]-index;
        if (weight > 0.f && (index < 0.f || index >= static_cast<float>(count))) return false;
        vertex.joints[j] = weight > 0.f ? static_cast<Word>(index) : 0u;
        vertex.weights[j] = weight;
        total += weight;
    }
    if (!(total > 0.f)) return false;
    const float reciprocal = 1.f/total;
    if (!meshFinite(reciprocal)) return false;
    for (auto& weight : vertex.weights) weight *= reciprocal;
    return true;
}

inline bool copyFace(const LLVolumeFace& source, bool rigged, MeshPart& part)
{
    // The writer validates these private copies before publication. Only
    // packed influences require a numeric conversion on the display thread.
    part.vertices.resize(source.mNumVertices);
    part.indices.assign(source.mIndices, source.mIndices+source.mNumIndices);
    for (S32 i=0; i<source.mNumVertices; ++i)
    {
        Vertex& v = part.vertices[i];
        std::copy_n(source.mPositions[i].getF32ptr(), 3, v.position.begin());
        std::copy_n(source.mNormals[i].getF32ptr(), 3, v.normal.begin());
        std::copy_n(source.mTexCoords[i].mV, 2, v.uv.begin());
        if (rigged && !unpackInfluences(source.mWeights[i], part.palette.size(), v)) return false;
    }
    return true;
}
} // namespace mesh_source

// Display thread only, after the main scene draw. No live references leave
// this function. Off-camera geometry need not have a GL vertex buffer.
inline void captureVolume(LLVOVolume& volume, MeshObject& dest, MeshBudget& budget, MeshStreams& streams)
{
    const auto* drawable = volume.mDrawable.get();
    const auto* source = volume.getVolume();
    if (volume.mGLTFAsset)
    {
        dest.issues |= MeshUnsupported;
        return;
    }
    if (!drawable || drawable->isDead() || drawable->isNew() || !source || volume.isNoLOD() ||
        (volume.isMesh() && (!source->isMeshAssetLoaded() ||
                             (!volume.getSkinInfo() && !volume.isSkinInfoUnavaliable()))))
    {
        dest.issues |= MeshMissing;
        return;
    }
    const bool rigged = drawable->isState(LLDrawable::RIGGED);
    const auto* skin = volume.getSkinInfo();
    // Skin data can arrive before the linkset rebuild marks its drawables.
    // A rigid copy in that interval would certify an unposed controller.
    if (!rigged && skin && (volume.isAttachment() || volume.getControlAvatar()))
    {
        dest.issues |= MeshNoPose;
        return;
    }
    auto* avatar = rigged ? volume.getAvatar() : nullptr;
    std::vector<Matrix> palette;
    if (rigged)
    {
        if (!dest.parent.slot || !skin || !avatar || avatar->isDead() ||
            !mesh_source::skinTransforms(*avatar, *skin, palette))
        {
            dest.issues |= MeshNoPose;
            return;
        }
    }
    else if (!mesh_source::rigidTransform(volume, *drawable, palette))
    {
        dest.issues |= MeshInvalid;
        return;
    }

    const S32 count = source->getNumVolumeFaces();
    if (count != drawable->getNumFaces()) dest.issues |= MeshCoverage;
    std::vector<bool> seen(static_cast<size_t>(count));
    for (S32 i=0; i<drawable->getNumFaces(); ++i)
    {
        const auto* face = drawable->getFace(i);
        const S32 offset = face ? face->getTEOffset() : -1;
        if (offset < 0 || offset >= count || seen[offset])
        {
            dest.issues |= MeshCoverage;
            continue;
        }
        seen[offset] = true;
        const LLVolumeFace& f = source->getVolumeFace(offset);
        // LLVolume::unpackVolumeFacesInternal's explicit NoGeometry entry.
        if (f.mNumVertices == 1 && f.mNumIndices == 3 && f.mIndices &&
            !(f.mIndices[0] | f.mIndices[1] | f.mIndices[2])) continue;
        if (face->isState(LLFace::RIGGED) != rigged ||
            (rigged && (!f.mWeights || face->mSkinInfo.get() != skin || face->mAvatar != avatar)))
        {
            dest.issues |= MeshNoPose;
            continue;
        }
        if (f.mNumVertices < 3 || f.mNumVertices > f.mNumAllocatedVertices ||
            f.mNumIndices < 3 || f.mNumIndices % 3 || !f.mPositions || !f.mNormals ||
            !f.mTexCoords || !f.mIndices)
        {
            dest.issues |= MeshInvalid;
            continue;
        }
        MeshPart part;
        part.face = static_cast<Word>(i);
        part.palette = palette;
        const Word issue=streams.admit(budget,part,&f,rigged,f.mNumVertices,f.mNumIndices,
                                      [&] {return mesh_source::copyFace(f,rigged,part);});
        if (issue)
        {
            dest.issues |= issue;
            if (issue==MeshLimit) return;
            continue;
        }
        dest.parts.push_back(std::move(part));
    }
    if (dest.parts.empty()) dest.issues |= MeshMissing;
}
} // namespace render_extract
