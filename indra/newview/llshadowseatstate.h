// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llface.h"
#include "llimagegl.h"
#include "llshadowdirtyfeed.h"
#include "llshadowmotion.h"
#include "llvertexbuffer.h"
#include "llviewertexture.h"
#include "llviewerobjectlist.h"
#include "llviewerregion.h"
#include "llvoavatar.h"
#include "llvovolume.h"
#include <cstring>
#include <cstdint>
#include <type_traits>
#include <vector>

namespace llshadowmotion
{

// Display boundary only. The journal compares the bridge extent separately.
// No lifetime is extended across frames. The incoming pointer is identity only.
inline bool snapshot(const LLUUID& id, const LLViewerObject* expected,
                     std::vector<std::uint8_t>& state, llprojectorpool::Aabb& extent,
                     bool ordinary)
{

    state.clear();
    if (!on_main_thread() || !expected || id.isNull()) return false;
    auto* root = gObjectList.findObject(id);
    if (!root || root!=expected || root->isDead() || root->getID()!=id || root->getParent() ||
        !root->getRegion() || root->getPCode()!=LL_PCODE_VOLUME) return false;
    auto* owner = root->mDrawable.get();
    if (!owner || owner->isDead() || owner->getParent() || !owner->isActive()) return false;
    // The bridge is a separate drawable. ACTIVE belongs to its owning prim.
    auto* bridge = owner->getSpatialBridge();
    if (!bridge || bridge->isDead() || bridge->mDrawable!=owner || bridge->getVObj().get()!=root ||
        bridge->mPartitionType!=LLViewerRegion::PARTITION_BRIDGE || bridge->mRegionp!=root->getRegion() ||
        !bridge->mOctree || !LLShadowDirtyFeed::extentsOf(bridge,extent)) return false;
    auto* outer = bridge->getSpatialGroup();
    if (!outer || outer->isDead() || !outer->getOctreeNode() || !outer->hasElement(bridge) ||
        bridge->getEntry()->getDrawable()!=bridge ||
        !outer->getSpatialPartition() || outer->getSpatialPartition()!=root->getRegion()->getSpatialPartition(
            LLViewerRegion::PARTITION_BRIDGE)) return false;

    const auto finite = [](float x) {
        std::uint32_t bits;
        static_assert(sizeof(bits) == sizeof(x));
        std::memcpy(&bits, &x, sizeof(bits));
        return (bits & 0x7f800000u) != 0x7f800000u;
    };
    for (unsigned i=0; i<3; ++i)
        if (!finite(extent.lo[i]) || !finite(extent.hi[i]) || extent.lo[i]>=extent.hi[i]) return false;

    // Append only explicit scalars and arrays. No object padding, hashes or
    // tolerances. The member and face counts delimit variable length records.
    std::vector<std::uint8_t> bytes;
    bytes.reserve(2048);
    const auto put = [&](const auto& value) {
        static_assert(std::is_trivially_copyable_v<std::remove_reference_t<decltype(value)>>);
        const auto* first = reinterpret_cast<const std::uint8_t*>(&value);
        bytes.insert(bytes.end(),first,first+sizeof(value));
    };
    const auto matrix = [&](const LLMatrix4& m) {
        for (const auto& row:m.mMatrix)
            for (float x:row) if (!finite(x)) return false;
        put(m.mMatrix);
        return true;
    };
    put(root->getRegion()); put(bridge); put(bridge->getEntry()); put(outer); put(outer->getSpatialPartition());
    std::vector<LLViewerOctreeEntry*> members;
    bool occupied = false;
    unsigned visited = 0;
    const auto inspect = [&](auto&& self, LLViewerObject* obj, LLViewerObject* parent) -> bool {

        if (++visited>512 || !obj || obj->isDead() || obj->isOrphaned() || obj->getParent()!=parent ||
            obj->getRegion()!=root->getRegion() || gObjectList.findObject(obj->getID())!=obj) return false;
        auto* d = obj->mDrawable.get();
        if (!d || d->isDead() || d->getVObj().get()!=obj || d->getParent()!=(parent ? parent->mDrawable.get() : nullptr))
            return false;
        put(obj->getID().mData); put(obj); put(d); put(obj->getPCode());
        if (obj->isAvatar())
        {
            auto* av = obj->asAvatar();
            if (!parent || !av || av->isControlAvatar() || av->mIsDummy || !av->isSitting()) return false;
            occupied = true;
            return true; // Avatar pose and worn objects belong to the dynamic layer.
        }
        // A rigid linkset has one root and direct prim children. A sitter
        // may be parented to either. Reject independently animated children.

        if ((parent && parent!=root) || !d->isActive() || d->isNew() || d->isAnimating() ||
            d->isState(LLDrawable::LIGHT | LLDrawable::RIGGED | LLDrawable::ANIMATED_CHILD |
                       LLDrawable::REBUILD_ALL | LLDrawable::REBUILD_RIGGED | LLDrawable::FOR_UNLOAD |
                       LLDrawable::INVISIBLE | LLDrawable::FORCE_INVISIBLE) ||
            (parent && d->getSpatialBridge()) || d->getRenderType()!=LLPipeline::RENDER_TYPE_VOLUME)
            return false;
        auto* group = d->getSpatialGroup();
        if (!group || group->isDead() || !group->getOctreeNode() || group->getSpatialPartition()!=bridge ||
            !group->hasElement(d) || d->getEntry()->getDrawable()!=d) return false;
        members.push_back(d->getEntry());

        auto* v = d->getVOVolume();
        if (!v || v->isSelected() || v->isAttachment() || v->getAvatar() || v->isAnimatedObject() ||
            v->flagUsePhysics() || (v->mPoolFlags & (LLViewerObject::POOL_MOVER | LLViewerObject::POOL_PHYSICAL)) ||
            !v->getVelocity().isExactlyZero() || !v->getAcceleration().isExactlyZero() ||
            !v->getAngularVelocity().isExactlyZero() || v->getLightParams() || v->getLightImageParams() ||
            v->getFlexibleObjectData() || v->getVolumeInterfaceID() || v->isRiggedMeshFast() ||
            v->mTextureAnimp || v->mTexAnimMode || v->mGLTFAsset || v->isVolumeGlobal() ||
            v->getVolumeChanged() || v->isReflectionProbe() || !v->mTEImages ||
            !v->getPosition().isFinite() || !v->getRotation().isFinite() || !v->getScale().isFinite()) return false;

        auto* geometry = v->getVolume();
        const U8 faces = v->getNumTEs();
        if (!geometry || !faces || geometry->getNumVolumeFaces()!=faces || d->getNumFaces()!=faces ||
            !matrix(d->getWorldMatrix()) || !matrix(d->getRenderMatrix()) ||
            !matrix(v->getRelativeXform())) return false;
        put(group); put(d->getEntry()); put(d->getScale().mV);
        put(v->getPosition().mV); put(v->getRotation().mQ); put(v->getScale().mV);
        put(geometry); put(v->getLOD()); put(geometry->getDetail()); put(geometry->getSculptLevel());
        put(geometry->getParams().getSculptID().mData); put(faces);
        for (U8 i=0; i<faces; ++i)
        {

            auto* face = d->getFace(i);
            const auto* te = v->getTE(i);
            if (!face || face->getDrawable()!=d || face->getViewerObject()!=obj || face->getTEOffset()!=i ||
                face->isState(LLFace::RIGGED | LLFace::TEXTURE_ANIM) || face->mTextureMatrix ||
                !te || !te->isGLTFRenderMaterialReady() || te->hasMedia()) return false;
            const auto& mesh = geometry->getVolumeFace(i);
            put(mesh.mPositions); put(mesh.mIndices); put(mesh.mNumVertices); put(mesh.mNumIndices);
            put(face); put(face->getVertexBuffer()); put(face->getPoolType());
            put(face->getGeomIndex()); put(face->getGeomCount()); put(face->getIndicesStart()); put(face->getIndicesCount());
            put(te->getID().mData); put(v->getTEImage(i)); put(te->getColor().mV); put(te->getTexGen());
            put(te->getScaleS()); put(te->getScaleT()); put(te->getOffsetS()); put(te->getOffsetT()); put(te->getRotation());
            const auto material = te->getMaterialParams();
            put(material.get());
            if (material) { put(material->getDiffuseAlphaMode()); put(material->getAlphaMaskCutoff()); }
            const auto* pbr = te->getGLTFRenderMaterial();
            put(pbr);
            if (ordinary)
            {

                // Unforced moves have no seat provenance. Only admit complete
                // untextured depth casters, with resident, in-range streams.
                const auto* image=v->getTEImage(i);
                const auto* gl=image ? image->getGLTexture() : nullptr;
                if (te->getColor().mV[3]!=1.f ||
                    (pbr ? pbr->mAlphaMode!=LLGLTFMaterial::ALPHA_MODE_OPAQUE :
                     material || !gl || gl->getComponents()!=3 || !gl->isGLTextureCreated())) return false;

                const auto* vb=face->getVertexBuffer();
                if (face->meshBinding().valid && (!vb || !vb->getMappedData()))
                {
                    const auto& mb = face->meshBinding();
                    if (!mb.slice.vertices || !mb.slice.indices) return false;
                    put(mb.slice.handle.epoch);
                    put(mb.slice.handle.id);
                    put(mb.slice.revision);
                    put(mb.slice.vertices);
                    put(mb.slice.indices);
                    put(v->getRelativeXform().mMatrix);
                }
                else if (!vb || !vb->hasDataType(LLVertexBuffer::TYPE_VERTEX) ||
                    face->getIndicesStart()<0 || size_t(face->getGeomIndex())+face->getGeomCount()>vb->getNumVerts() ||
                    size_t(face->getIndicesStart())+face->getIndicesCount()>vb->getNumIndices() ||
                    !opaqueStream(bytes,Journal<LLUUID>::maxSnapshot,vb->getMappedData(),vb->getSize(),
                        vb->getOffset(LLVertexBuffer::TYPE_VERTEX),vb->getMappedIndices(),vb->getIndicesSize(),
                        face->getGeomIndex(),face->getGeomCount(),face->getIndicesStart(),face->getIndicesCount()))
                    return false;
            }
            if (pbr)
            {
                constexpr auto base = LLGLTFMaterial::GLTF_TEXTURE_INFO_BASE_COLOR;
                const auto& uv = pbr->mTextureTransform[base];
                put(pbr->mTextureId[base].mData); put(uv.mScale.mV); put(uv.mOffset.mV); put(uv.mRotation);
                put(pbr->mBaseColor.mV); put(pbr->mAlphaMode); put(pbr->mAlphaCutoff); put(pbr->mDoubleSided);
            }
        }

        if (bytes.size()>Journal<LLUUID>::maxSnapshot) return false;
        put(obj->getChildren().size());
        bool seated = false;
        for (const auto& child:obj->getChildren())
        {
            if (!self(self,child.get(),obj)) return false;
            seated |= child->isAvatar();
        }

        return seated==obj->isSeat();
    };
    if (!inspect(inspect,root,nullptr) || occupied==ordinary) return false;

    // Prove the reverse membership too. A leftover, duplicate or unlinked
    // drawable in the bridge invalidates the entire snapshot.
    const auto match = [&](auto&& self, const OctreeNode* node) -> bool {
        if (!node) return false;
        for (auto it=node->getDataBegin(); it!=node->getDataEnd(); ++it)
        {
            const auto found = std::find(members.begin(),members.end(),it->get());
            if (found==members.end()) return false;
            *found = members.back();
            members.pop_back();
        }
        for (U32 i=0; i<node->getChildCount(); ++i)
            if (!self(self,node->getChild(i))) return false;
        return true;
    };
    if (!match(match,bridge->mOctree) || !members.empty()) return false;
    state.swap(bytes);
    return true;
}
}
