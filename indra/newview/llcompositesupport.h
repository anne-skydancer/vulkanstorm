// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "lldrawable.h"
#include "lldrawpool.h"
#include "llface.h"
#include "llgltfmaterial.h"
#include "llmaterial.h"
#include "llspatialpartition.h"
#include "lltextureentry.h"
#include "llviewerregion.h"
#include "llvoavatar.h"
#include "llvovolume.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace llcomposite
{
namespace support
{
// One agent-space octree walk for five vertical segments. A single narrow
// obstruction or a seam may hide one probe. The remaining probes must span
// both axes and agree within the lighting shader's receiver tolerance.
struct Search
{
    static constexpr float reach = .48f;
    static constexpr float depth = 2.75f;
    static constexpr float tolerance = .006f;
    const LLVector3& origin;
    std::array<float,5> heights;

    explicit Search(const LLVector3& p) : origin(p)
    {
        heights.fill(origin[2]-depth-1.f);
    }

    bool overlaps(const LLVector4a* ext) const
    {
        const auto* lo = ext[0].getF32ptr();
        const auto* hi = ext[1].getF32ptr();
        return lo[0]<=origin[0]+reach && hi[0]>=origin[0]-reach &&
               lo[1]<=origin[1]+reach && hi[1]>=origin[1]-reach &&
               lo[2]<origin[2] && hi[2]>=origin[2]-depth;
    }

    static bool opaque(const LLVOVolume& volume, const LLDrawable& drawable, S32 i)
    {
        const auto* face = drawable.getFace(i);
        const auto* te = volume.getTE(U8(i));
        if (!face || face->getTEOffset()!=i || !te || te->hasMedia()) return false;
        if (const auto* pbr = te->getGLTFRenderMaterial())
            return pbr->mAlphaMode==LLGLTFMaterial::ALPHA_MODE_OPAQUE;
        if (te->getColor().mV[3]!=1.f) return false;
        if (const auto mat = te->getMaterialParams())
            return mat->getDiffuseAlphaMode()==LLMaterial::DIFFUSE_ALPHA_MODE_NONE ||
                   mat->getDiffuseAlphaMode()==LLMaterial::DIFFUSE_ALPHA_MODE_EMISSIVE;
        const auto pool = face->getPoolType();
        return pool && pool!=LLDrawPool::POOL_ALPHA && pool!=LLDrawPool::POOL_ALPHA_MASK &&
               pool!=LLDrawPool::POOL_ALPHA_PRE_WATER && pool!=LLDrawPool::POOL_ALPHA_POST_WATER;
    }

    void sample(LLDrawable& drawable)
    {
        if (drawable.isDead() || drawable.isNew() || drawable.isActive() || drawable.isSpatialBridge() ||
            drawable.isState(LLDrawable::RIGGED | LLDrawable::ANIMATED_CHILD |
                             LLDrawable::INVISIBLE | LLDrawable::FORCE_INVISIBLE)) return;
        auto* volume = drawable.getVOVolume();
        if (!volume || volume->isDead() || volume->isAttachment() || volume->isReflectionProbe() ||
            volume->flagUsePhysics() || volume->isFlexibleFast() || volume->isAnimatedObject() ||
            volume->mGLTFAsset || volume->isNoLOD()) return;
        auto* mesh = volume->getVolume();
        if (!mesh || (volume->isMesh() && !mesh->isMeshAssetLoaded())) return;
        const S32 count = mesh->getNumVolumeFaces();
        if (count!=drawable.getNumFaces() || count>volume->getNumTEs()) return;
        const auto* ext = drawable.getSpatialExtents();
        const auto* lo = ext[0].getF32ptr();
        const auto* hi = ext[1].getF32ptr();
        constexpr float offsets[][2] = {{0,0},{reach,0},{-reach,0},{0,reach},{0,-reach}};
        for (size_t j=0; j<heights.size(); ++j)
        {
            const float x = origin[0]+offsets[j][0], y = origin[1]+offsets[j][1];
            if (x<lo[0] || x>hi[0] || y<lo[1] || y>hi[1] || hi[2]<=heights[j]) continue;
            LLVector4a start, end, hit;
            start.load3(volume->agentPositionToVolume(LLVector3(x,y,origin[2])).mV);
            end.load3(volume->agentPositionToVolume(LLVector3(x,y,origin[2]-depth)).mV);
            for (S32 i=0; i<count; ++i)
            {
                if (!opaque(*volume,drawable,i)) continue;
                const auto& f = mesh->getVolumeFace(i);
                if (f.mNumVertices<3 || f.mNumIndices<3 || !f.mIndices || !f.mPositions) continue;
                // Query LLVolume directly. No UI picking, texture sampling,
                // visibility stamps, click-action rules or rigged rebuilds.
                if (mesh->lineSegmentIntersect(start,end,i,&hit)<0) continue;
                const float z = volume->volumePositionToAgent(LLVector3(hit.getF32ptr()))[2];
                if (z<origin[2] && z>heights[j]) heights[j]=z;
            }
        }
    }

    void visit(const OctreeNode& node)
    {
        for (auto it=node.getDataBegin(); it!=node.getDataEnd(); ++it)
        {
            const auto* entry = (*it).get();
            if (!entry || !overlaps(entry->getSpatialExtents())) continue;
            if (auto* drawable = static_cast<LLDrawable*>(entry->getDrawable())) sample(*drawable);
        }
        for (U32 i=0; i<node.getChildCount(); ++i)
        {
            const auto* child = node.getChild(i);
            auto* group = static_cast<LLSpatialGroup*>(child->getListener(0));
            if (group && !group->isDead() && (group->isDirty() || overlaps(group->getExtents())))
                visit(*child);
        }
    }

    bool result(float& ground)
    {
        std::sort(heights.begin(),heights.end());
        const float median = heights[2];
        if (!(median>=origin[2]-depth && median<origin[2])) return false;
        if (std::min(heights[3]-heights[0],heights[4]-heights[1])>tolerance) return false;
        ground = median;
        return true;
    }
};
}

// Display thread only. LLVolume may lazily create its internal triangle
// octree. No world objects, heights or candidate pointers survive this call.
inline bool findFloor(LLVOAvatar& avatar, const LLVector3& origin, float& ground)
{
    auto* region = avatar.getRegion();
    if (!region || avatar.isDead()) return false;
    auto* partition = region->getSpatialPartition(LLViewerRegion::PARTITION_VOLUME);
    if (!partition || !partition->mOctree || partition->isBridge()) return false;
    support::Search search(origin);
    search.visit(*partition->mOctree);
    return search.result(ground);
}
}
