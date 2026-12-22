// SPDX-License-Identifier: GPL-3.0-or-later
#include "llviewerprecompiledheaders.h"

#include "llmeshscene.h"

#include "lldrawable.h"
#include "lldrawpool.h"
#include "lldrawpoolbump.h"
#include "llface.h"
#include "llfetchedgltfmaterial.h"
#include "llgeometrydevice.h"
#include "llmaterial.h"
#include "llmeshgl46.h"
#include "llmodel.h"
#include "llshadowdirtyfeed.h"
#include "llskinningutil.h"
#include "llsky.h"
#include "llspatialpartition.h"
#include "llstochasticlayerrank.h"
#include "llstochasticstate.h"
#include "lltextureentry.h"
#include "llviewershadermgr.h"
#include "llviewerregion.h"
#include "llviewertexture.h"
#include "llvoavatar.h"
#include "llvosky.h"
#include "llvovolume.h"
#include "llworld.h"
#include "pipeline.h"
#include "glm/gtc/type_ptr.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace llmeshscene
{
#if !LL_HAS_GL46_DEVICE
void reset() noexcept {}
void registerOrMarkVolume(LLVOVolume*, std::uint32_t) noexcept {}
void unregisterVolume(LLVOVolume*) noexcept {}
void notifyVolumeTransformChanged(LLVOVolume*) noexcept {}
void notifyVolumeMediaChanged(LLVOVolume*) noexcept {}
void notifyFaceDirty(LLFace*, std::uint32_t) noexcept {}
void notifyFaceMediaChanged(LLFace*) noexcept {}
void notifyFaceDestroyed(LLFace*) noexcept {}
void notifyGltfBaseResolved(const LLUUID&) noexcept {}
void notifyGltfMaterialInstanceChanged(const LLGLTFMaterial*) noexcept {}
void noteAgentShift(const LLVector3&) noexcept {}
void prepareDisplay() noexcept {}
void syncNewArrivalsBeforeView() noexcept {}
void syncDirtyNow() noexcept {}
bool tryResortVolumeAlphaGroupInPlace(LLSpatialGroup*) noexcept { return false; }
bool eligibleVolume(const LLVOVolume*) noexcept { return false; }
bool actorReadyForMeshStore(const LLVOAvatar*) noexcept { return false; }
bool volumeReadyForMeshStore(const LLVOVolume*) noexcept { return false; }
std::uint8_t regionSlotFor(const LLViewerRegion*) noexcept { return 0; }
void populateViewBlock(render::mesh_records::MeshViewBlock&, const float*, const float*, float, float, float, float) noexcept {}
SceneCounters counters() noexcept { return {}; }
#else

namespace
{
using namespace render::mesh;
using namespace render::mesh_records;
using namespace render::slabs;

constexpr std::size_t kDiscretionarySliceUploadBudget = 768;

// FNV-1a / SplitMix64 128-bit digest helper for procedural volume shapes, sculpts, and bind-shape matrices.
AssetId hashBytes128(const void* data, std::size_t len, std::uint64_t seedA = 0xcbf29ce484222325ull) noexcept
{
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::uint64_t h1 = seedA;
    std::uint64_t h2 = seedA ^ 0x9e3779b97f4a7c15ull;
    for (std::size_t i = 0; i < len; ++i)
    {
        h1 ^= bytes[i];
        h1 *= 0x100000001b3ull;
        h2 ^= std::uint64_t(bytes[i]) + 0x9e3779b97f4a7c15ull + (h2 << 6) + (h2 >> 2);
    }
    auto mix = [](std::uint64_t z) noexcept
    {
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    };
    h1 = mix(h1);
    h2 = mix(h2);
    AssetId out{};
    std::memcpy(out.data(), &h1, 8);
    std::memcpy(out.data() + 8, &h2, 8);
    return out;
}

LLMatrix3 extractUpper3x3(const LLMatrix4& m) noexcept
{
    LLMatrix3 out;
    for (int r = 0; r < 3; ++r)
    {
        for (int c = 0; c < 3; ++c)
        {
            out.mMatrix[r][c] = m.mMatrix[r][c];
        }
    }
    return out;
}

struct BindNormalsCache
{
    struct Row
    {
        LLMatrix4a shape;
        LLMatrix4a normal;
    };
    std::array<Row, 16> rows{};
    std::size_t count{0};
    std::size_t next{0};

    const LLMatrix4a& resolve(const LLMatrix4a& shape) noexcept
    {
        for (std::size_t i = 0; i < count; ++i)
        {
            if (std::memcmp(&rows[i].shape, &shape, sizeof(shape)) == 0)
            {
                return rows[i].normal;
            }
        }
        const std::size_t slot = (count < rows.size()) ? count++ : (next++ % rows.size());
        rows[slot].shape = shape;
        LLMatrix4 tmp(shape.getF32ptr());
        tmp.invert();
        tmp.transpose();
        rows[slot].normal.loadu(tmp);
        return rows[slot].normal;
    }
};

struct BumpRefreshSignature
{
    std::uint8_t bumpCode{};
    std::int32_t shiftedMaxDim{-1};
    float scaleS{}, scaleT{}, rotation{};
    float lightRay[3]{};
    bool isActive{};
    float activeQuat[4]{};

    bool operator==(const BumpRefreshSignature& o) const noexcept
    {
        return std::memcmp(this, &o, sizeof(*this)) == 0;
    }
};

using PrivateUvAlloc = render::slabs::PrivateUvPool<llgeometry::gl46::GlSlabBackend>::Allocation;

struct FaceEntry
{
    Handle meshHandle{};
    Slice slice{};
    RowSlot lookSlot{};
    std::optional<PrivateUvAlloc> privateUv{};
    BumpRefreshSignature bumpSig{};
    std::uint64_t publishedMeshRev{};
    std::uint64_t lookRevision{1};
    std::uint8_t stochasticRank{};
    bool hasClassicBump{};
    bool lookReady{};
};

struct VolumeEntry
{
    LLVOVolume* volume{};
    std::uint32_t objectSerial{};
    std::uint32_t continuityEpoch{1};
    RowSlot placementSlot{};
    LLMatrix4 lastPublishedModel{};
    bool hasPublishedModel{};
    bool lastAgentSpace{};
    llprojectorpool::Aabb lastAabb{};
    bool hasLastAabb{};
    std::uint32_t dirtyBits{kDirtyAll};
    bool queuedDirty{};
    bool isNewlyCreated{true};
    bool ready{};
    std::int32_t lastLod{-1};
    std::int32_t lastSculptLevel{-2};
    std::uint64_t contentRevision{1};
    std::vector<LLUUID> baseAssetIds;
    std::vector<const LLGLTFMaterial*> baseMaterialPtrs;
    std::vector<FaceEntry> faces;
};

const LLVOAvatar* resolveVolumeActor(const LLVOVolume* volume) noexcept
{
    if (!volume) return nullptr;
    if (volume->isAnimatedObject())
    {
        return reinterpret_cast<const LLVOAvatar*>(volume->getControlAvatar());
    }
    if (volume->isAttachment())
    {
        return volume->getAvatar();
    }
    return nullptr;
}

bool faceIsRiggedNow(const LLVOVolume* vobj, const LLFace* facep) noexcept
{
    if (!vobj || !facep) return false;
    if (facep->isState(LLFace::RIGGED) && facep->mSkinInfo.notNull() && facep->mAvatar != nullptr)
    {
        return true;
    }
    return false;
}

bool faceEntersBlendedStochastic(const LLVOVolume* vobj, const LLFace* facep, const LLTextureEntry* tep) noexcept
{
    if (!vobj || !facep || !tep) return false;
    if (facep->getPoolType() == LLDrawPool::POOL_ALPHA)
    {
        return true;
    }
    if (const auto* gltf = static_cast<const LLFetchedGLTFMaterial*>(tep->getGLTFRenderMaterial()))
    {
        return gltf->mAlphaMode == LLGLTFMaterial::ALPHA_MODE_BLEND;
    }
    if (const auto* mat = tep->getMaterialParams().get())
    {
        if (!mat->isEmpty() && mat->getDiffuseAlphaMode() == LLMaterial::DIFFUSE_ALPHA_MODE_BLEND)
        {
            return true;
        }
    }
    return tep->getColor().mV[3] < 0.999f;
}

class SceneManager final
{
    std::thread::id mMainThread{std::this_thread::get_id()};
    std::unordered_map<const LLVOVolume*, VolumeEntry> mVolumes;
    std::vector<LLVOVolume*> mDirtyQueue;
    std::unordered_map<LLUUID, std::unordered_set<LLVOVolume*>> mGltfAssetSubscribers;
    std::unordered_map<const LLGLTFMaterial*, std::unordered_set<LLVOVolume*>> mGltfPtrSubscribers;
    std::unordered_map<const LLViewerRegion*, std::uint8_t> mRegionSlots;
    std::array<const LLViewerRegion*, kMaxViewRegions> mSlotRegions{};
    std::unordered_map<const LLVOAvatar*, bool> mActorReady;
    BindNormalsCache mBindNormals;
    LLVector3 mLastBumpLightRay{0.f, 0.f, 0.f};
    bool mHasBumpLightRay{false};
    std::uint32_t mNextObjectSerial{1};
    bool mInOuterDisplayPrepared{false};
    SceneCounters mCounters{};

    bool onMainThread() const noexcept
    {
        return std::this_thread::get_id() == mMainThread;
    }

    std::uint32_t nextObjectSerial() noexcept
    {
        std::uint32_t s = mNextObjectSerial++;
        if ((s & 0x00FFFFFFu) == 0)
        {
            s = mNextObjectSerial++;
        }
        return s & 0x00FFFFFFu;
    }

    void enqueueDirty(VolumeEntry& entry, std::uint32_t bits) noexcept
    {
        entry.dirtyBits |= bits;
        if (!entry.queuedDirty)
        {
            entry.queuedDirty = true;
            mDirtyQueue.push_back(entry.volume);
        }
    }

    void detachGltfSubscriptions(VolumeEntry& entry) noexcept
    {
        for (const auto& id : entry.baseAssetIds)
        {
            auto it = mGltfAssetSubscribers.find(id);
            if (it != mGltfAssetSubscribers.end())
            {
                it->second.erase(entry.volume);
                if (it->second.empty()) mGltfAssetSubscribers.erase(it);
            }
        }
        entry.baseAssetIds.clear();

        for (const auto* ptr : entry.baseMaterialPtrs)
        {
            auto it = mGltfPtrSubscribers.find(ptr);
            if (it != mGltfPtrSubscribers.end())
            {
                it->second.erase(entry.volume);
                if (it->second.empty()) mGltfPtrSubscribers.erase(it);
            }
        }
        entry.baseMaterialPtrs.clear();
    }

    void refreshGltfSubscriptions(VolumeEntry& entry) noexcept
    {
        detachGltfSubscriptions(entry);
        LLVOVolume* vobj = entry.volume;
        if (!vobj) return;
        const S32 numTes = vobj->getNumTEs();
        for (S32 i = 0; i < numTes; ++i)
        {
            const LLTextureEntry* te = vobj->getTE(i);
            if (!te) continue;
            const LLGLTFMaterial* baseMat = te->getGLTFMaterial();
            const LLUUID matId = te->getMaterialID().asUUID();
            if (baseMat)
            {
                entry.baseMaterialPtrs.push_back(baseMat);
                mGltfPtrSubscribers[baseMat].insert(vobj);
            }
            if (matId.notNull() && (baseMat != nullptr || te->getGLTFRenderMaterial() != nullptr))
            {
                entry.baseAssetIds.push_back(matId);
                mGltfAssetSubscribers[matId].insert(vobj);
            }
        }
    }

    static LLVector3 currentBumpPrimaryLightRay() noexcept
    {
        if (!gSky.mVOSkyp.notNull())
        {
            return LLVector3(0.f, 0.f, 1.f);
        }
        const LLVector3 sunRay = gSky.mVOSkyp->mBumpSunDir;
        const LLVector3 moonRay = gSky.mVOSkyp->getMoon().getDirection();
        return (sunRay.mV[VZ] > 0.f) ? sunRay : moonRay;
    }

    void rebuildRegionSlots() noexcept
    {
        mRegionSlots.clear();
        mSlotRegions.fill(nullptr);
        if (!LLWorld::instanceExists()) return;
        std::uint8_t nextSlot = 1;
        for (LLViewerRegion* region : LLWorld::getInstance()->getRegionList())
        {
            if (!region) continue;
            if (nextSlot < kMaxViewRegions)
            {
                mRegionSlots[region] = nextSlot;
                mSlotRegions[nextSlot] = region;
                ++nextSlot;
            }
        }
    }

    // H21 & codex_area5_decals §2: Recompute sibling stochastic layer ranks from the source
    // LLVOVolume in ascending TE order BEFORE any camera visibility culling.
    void recomputeObjectStochasticRanks(VolumeEntry& entry) noexcept
    {
        LLVOVolume* vobj = entry.volume;
        LLDrawable* drawable = vobj ? vobj->mDrawable.get() : nullptr;
        const LLVolume* vol = vobj ? vobj->getVolume() : nullptr;
        if (!vobj || !drawable || !vol) return;

        const S32 numFaces = std::min<S32>({drawable->getNumFaces(), vol->getNumVolumeFaces(), S32(entry.faces.size())});
        if (numFaces <= 0) return;

        std::vector<S32> eligibleIndices;
        std::vector<LLStochasticLayerRank::Box> boxes;
        eligibleIndices.reserve(numFaces);
        boxes.reserve(numFaces);

        for (S32 f = 0; f < numFaces; ++f)
        {
            LLFace* facep = drawable->getFace(f);
            const LLTextureEntry* tep = vobj->getTE(f);
            const LLVolumeFace& vf = vol->getVolumeFace(f);
            if (facep && tep && vf.mExtents && faceEntersBlendedStochastic(vobj, facep, tep))
            {
                const float* lo = vf.mExtents[0].getF32ptr();
                const float* hi = vf.mExtents[1].getF32ptr();
                eligibleIndices.push_back(f);
                boxes.push_back({{lo[0], lo[1], lo[2]}, {hi[0], hi[1], hi[2]}});
            }
        }

        std::vector<std::uint8_t> newRanks(numFaces, 0);
        if (!eligibleIndices.empty())
        {
            LLStochasticLayerRank::assign(
                boxes.size(),
                [&](std::size_t idx) { return boxes[idx]; },
                [&](std::size_t idx, std::uint8_t r) { newRanks[eligibleIndices[idx]] = r; });
        }

        for (S32 f = 0; f < numFaces; ++f)
        {
            LLFace* facep = drawable->getFace(f);
            if (facep)
            {
                facep->setStochasticRank(newRanks[f]);
            }
            if (entry.faces[f].stochasticRank != newRanks[f])
            {
                entry.faces[f].stochasticRank = newRanks[f];
                entry.dirtyBits |= kDirtyLook;
                ++mCounters.siblingRankUpdates;
            }
        }
    }

    bool updateVolumePlacement(llgeometry::gl46::GlMeshRuntime& rt, VolumeEntry& entry, std::uint8_t& outRegionSlot) noexcept
    {
        LLVOVolume* vobj = entry.volume;
        LLDrawable* drawable = vobj ? vobj->mDrawable.get() : nullptr;
        if (!vobj || !drawable) return false;

        bool agentSpace = false;
        outRegionSlot = 0;
        const bool animatedChild = drawable->isState(LLDrawable::ANIMATED_CHILD);
        if (animatedChild)
        {
            vobj->updateRelativeXform(true);
        }
        LLMatrix4 model = vobj->getRelativeXform();
        LLMatrix3 normalMat = vobj->getRelativeXformInvTrans();
        if (animatedChild)
        {
            vobj->updateRelativeXform(false);
        }

        if (animatedChild)
        {
            agentSpace = true;
            model *= drawable->getWorldMatrix();
            LLMatrix4 invT = model;
            invT.invert();
            invT.transpose();
            normalMat = extractUpper3x3(invT);
        }
        else if (drawable->isActive())
        {
            agentSpace = true;
            model *= drawable->getRenderMatrix();
            LLMatrix4 invT = model;
            invT.invert();
            invT.transpose();
            normalMat = extractUpper3x3(invT);
        }
        else
        {
            const LLViewerRegion* region = drawable->getRegion();
            const auto slotIt = mRegionSlots.find(region);
            if (slotIt != mRegionSlots.end() && slotIt->second != 0)
            {
                outRegionSlot = slotIt->second;
            }
            else if (region)
            {
                agentSpace = true;
                model *= region->mRenderMatrix;
            }
        }

        // H18: Invalidate BOTH old and new world AABBs in LLShadowDirtyFeed when a fixed caster moves.
        llprojectorpool::Aabb curAabb{};
        const bool hasCurAabb = LLShadowDirtyFeed::extentsOf(drawable, curAabb);
        const bool modelChanged = !entry.hasPublishedModel ||
                                  entry.lastAgentSpace != agentSpace ||
                                  std::memcmp(entry.lastPublishedModel.mMatrix, model.mMatrix, sizeof(model.mMatrix)) != 0;
        if (modelChanged)
        {
            if (entry.hasLastAabb)
            {
                LLShadowDirtyFeed::pushBox(entry.lastAabb, LLShadowDirtyFeed::Cause::Edit);
            }
            if (hasCurAabb)
            {
                LLShadowDirtyFeed::pushBox(curAabb, LLShadowDirtyFeed::Cause::Edit);
            }
        }
        if (hasCurAabb)
        {
            entry.lastAabb = curAabb;
            entry.hasLastAabb = true;
        }

        PlacementRecord rec{};
        for (int c = 0; c < 4; ++c)
        {
            rec.model[c] = {model.mMatrix[c][0], model.mMatrix[c][1], model.mMatrix[c][2], model.mMatrix[c][3]};
        }
        for (int c = 0; c < 3; ++c)
        {
            rec.direction[c] = {normalMat.mMatrix[c][0], normalMat.mMatrix[c][1], normalMat.mMatrix[c][2], 0.f};
        }

        const LLMatrix4& prevSrc = (entry.hasPublishedModel && entry.lastAgentSpace == agentSpace)
            ? entry.lastPublishedModel
            : model;
        for (int c = 0; c < 4; ++c)
        {
            rec.previous[c] = {prevSrc.mMatrix[c][0], prevSrc.mMatrix[c][1], prevSrc.mMatrix[c][2], prevSrc.mMatrix[c][3]};
        }
        if (entry.hasPublishedModel && entry.lastAgentSpace != agentSpace)
        {
            ++entry.continuityEpoch;
        }

        const LLVector3 planarScale = vobj->isVolumeGlobal() ? LLVector3(1.f, 1.f, 1.f) : vobj->getScale();
        rec.scale = {planarScale.mV[0], planarScale.mV[1], planarScale.mV[2], 0.f};

        std::uint32_t flags = kPlacementValid;
        if (agentSpace) flags |= kPlacementAgentSpace;
        if (drawable->isActive()) flags |= kPlacementActive;
        std::uint32_t movedStamp = entry.placementSlot
            ? rt.placements().shadowRow(entry.placementSlot).meta.x
            : rt.displaySerial();
        if (modelChanged)
        {
            movedStamp = rt.displaySerial();
            if (entry.hasPublishedModel && entry.lastAgentSpace == agentSpace)
            {
                flags |= kPlacementHasHistory;
            }
        }
        else if (entry.placementSlot)
        {
            flags |= (rt.placements().shadowRow(entry.placementSlot).meta.w & kPlacementHasHistory);
        }
        rec.meta = {movedStamp, entry.continuityEpoch, entry.objectSerial, flags};

        if (!entry.placementSlot)
        {
            auto slot = rt.placements().acquire(rec);
            if (!slot) return false;
            entry.placementSlot = *slot;
        }
        else if (modelChanged || (entry.dirtyBits & kDirtyPlacement) != 0)
        {
            rt.placements().update(entry.placementSlot, rec);
        }

        entry.lastPublishedModel = model;
        entry.lastAgentSpace = agentSpace;
        entry.hasPublishedModel = true;
        return true;
    }

    // H6: Compute exact SSE legacy bump UV1 matching LLFace::getGeometryVolume::normalize3fast().
    void computeLegacyBumpUv1(const LLVOVolume* vobj,
                              const LLFace* facep,
                              S32 faceIdx,
                              const LLVolumeFace& vf,
                              bool rigged,
                              const LLVector3& primaryLightRay,
                              std::vector<float>& outUvPairs) noexcept
    {
        const S32 n = vf.mNumVertices;
        outUvPairs.resize(std::size_t(n) * 2u);
        const LLTextureEntry* tep = facep->getTextureEntry();
        const U8 bumpCode = tep ? tep->getBumpmap() : 0;

        float offsetMultiple = 1.f / 256.f;
        if (bumpCode == BE_NO_BUMP)
        {
            offsetMultiple = 0.f;
        }
        else if (bumpCode == BE_BRIGHTNESS || bumpCode == BE_DARKNESS)
        {
            LLViewerTexture* diff = facep->getTexture(LLRender::DIFFUSE_MAP);
            if (diff && diff->hasGLTexture())
            {
                const S32 discard = diff->getDiscardLevel();
                S32 maxSize = llmax(diff->getWidth(), diff->getHeight());
                if (discard > 0) maxSize <<= discard;
                if (maxSize > 0) offsetMultiple = 2.f / static_cast<float>(maxSize);
            }
        }

        const float sScale = tep ? tep->getScaleS() : 1.f;
        const float tScale = tep ? tep->getScaleT() : 1.f;
        const float rot = tep ? tep->getRotation() : 0.f;
        const float cosAng = std::cos(rot);
        const float sinAng = std::sin(rot);
        float offS = 0.f, offT = 0.f;
        if (tep) tep->getOffset(&offS, &offT);

        LLVector4a binormalDir(-sinAng, cosAng, 0.f);
        LLVector4a bumpSLight;
        LLVector4a bumpTLight;
        bumpSLight.load3((offsetMultiple * sScale * primaryLightRay).mV);
        bumpTLight.load3((offsetMultiple * tScale * primaryLightRay).mV);

        LLMatrix4a matNormal;
        if (rigged && facep->mSkinInfo.notNull())
        {
            matNormal = mBindNormals.resolve(facep->mSkinInfo->mBindShapeMatrix);
        }
        else
        {
            matNormal.loadu(vobj->getRelativeXformInvTrans());
        }

        const LLDrawable* drawable = facep->getDrawable();
        const bool isActive = drawable && drawable->isActive();
        LLQuaternion bumpQuat;
        if (isActive)
        {
            bumpQuat = LLQuaternion(drawable->getRenderMatrix());
        }

        const bool doPlanar = tep && (tep->getTexGen() == LLTextureEntry::TEX_GEN_PLANAR);
        const LLVector3 planarScale = vobj->isVolumeGlobal() ? LLVector3(1.f, 1.f, 1.f) : vobj->getScale();
        const bool doAnim = facep->isState(LLFace::TEXTURE_ANIM) && facep->mTextureMatrix != nullptr;

        for (S32 i = 0; i < n; ++i)
        {
            LLVector2 baseTc = vf.mTexCoords ? vf.mTexCoords[i] : LLVector2(0.f, 0.f);
            if (doPlanar)
            {
                const float* p = vf.mPositions[i].getF32ptr();
                const float* nm = vf.mNormals[i].getF32ptr();
                const LLVector3 vec(p[0] * planarScale.mV[0], p[1] * planarScale.mV[1], p[2] * planarScale.mV[2]);
                const LLVector3 norm(nm[0], nm[1], nm[2]);
                LLVector3 binorm;
                if (std::fabs(norm.mV[0]) >= 0.5f)
                {
                    binorm.set(0.f, norm.mV[0] < 0.f ? -1.f : 1.f, 0.f);
                }
                else
                {
                    binorm.set(norm.mV[1] > 0.f ? -1.f : 1.f, 0.f, 0.f);
                }
                const LLVector3 tang = binorm % norm;
                const float px = (tang * vec) * 2.f - 0.5f;
                const float py = (binorm * vec) * 2.f - 0.5f;
                baseTc.set(1.f + py, -px);
            }
            if (doAnim)
            {
                const LLMatrix4& tm = *facep->mTextureMatrix;
                const float u = baseTc.mV[0];
                const float v = baseTc.mV[1];
                baseTc.mV[0] = (u * tm.mMatrix[0][0] + v * tm.mMatrix[1][0]) + tm.mMatrix[3][0];
                baseTc.mV[1] = (u * tm.mMatrix[0][1] + v * tm.mMatrix[1][1]) + tm.mMatrix[3][1];
            }
            else if (tep)
            {
                const float px = baseTc.mV[0] - 0.5f;
                const float py = baseTc.mV[1] - 0.5f;
                const float rx = px * cosAng + py * sinAng;
                const float ry = -px * sinAng + py * cosAng;
                baseTc.mV[0] = rx * sScale + (offS + 0.5f);
                baseTc.mV[1] = ry * tScale + (offT + 0.5f);
            }

            LLVector4a srcTan = vf.mTangents ? vf.mTangents[i] : LLVector4a(1.f, 0.f, 0.f, 1.f);
            LLVector4a binorm;
            binorm.setCross3(vf.mNormals[i], srcTan);
            binorm.mul(srcTan.getF32ptr()[3]);

            LLMatrix4a tangentToObj;
            tangentToObj.setRows(srcTan, binorm, vf.mNormals[i]);

            LLVector4a t0, tangWorld;
            tangentToObj.rotate(LLVector4a(cosAng, sinAng, 0.f), t0);
            matNormal.rotate(t0, tangWorld);
            if (isActive)
            {
                LLVector3 tv(tangWorld.getF32ptr());
                tv *= bumpQuat;
                tangWorld.load3(tv.mV);
            }
            tangWorld.normalize3fast();

            LLVector4a t1, binormWorld;
            tangentToObj.rotate(binormalDir, t1);
            matNormal.rotate(t1, binormWorld);
            if (isActive)
            {
                LLVector3 bv(binormWorld.getF32ptr());
                bv *= bumpQuat;
                binormWorld.load3(bv.mV);
            }
            binormWorld.normalize3fast();

            outUvPairs[std::size_t(i) * 2u + 0] = baseTc.mV[0] + bumpSLight.dot3(tangWorld).getF32();
            outUvPairs[std::size_t(i) * 2u + 1] = baseTc.mV[1] + bumpTLight.dot3(binormWorld).getF32();
        }
        (void)faceIdx;
    }

    Key buildMeshKey(const LLVOVolume* vobj, S32 faceIdx, bool rigged, const LLMeshSkinInfo* skin) const noexcept
    {
        Key key{};
        const LLVolume* vol = vobj->getVolume();
        key.lod = static_cast<Index>(std::max<S32>(0, vobj->getLOD()));
        key.face = static_cast<Index>(faceIdx);

        if (vobj->isMesh())
        {
            const LLUUID& meshId = vol->getParams().getSculptID();
            std::memcpy(key.asset.data(), meshId.mData, 16);
        }
        else if (vobj->isSculpted())
        {
            struct SculptDigestInput
            {
                std::uint8_t id[16];
                std::uint8_t sculptType;
                std::int32_t sculptLevel;
            } s{};
            std::memcpy(s.id, vol->getParams().getSculptID().mData, 16);
            s.sculptType = vol->getParams().getSculptType();
            s.sculptLevel = vol->getSculptLevel();
            key.asset = hashBytes128(&s, sizeof(s), 0x5c0197ull);
        }
        else
        {
            // Canonical procedural volume shape digest so identical prims share 1 MeshStore slice.
            const LLVolumeParams& vp = vol->getParams();
            struct PrimShape
            {
                float detail;
                std::uint8_t curveP, curveC;
                float beginP, endP, beginS, endS, hollow;
                float scaleX, scaleY, shearX, shearY, twistBegin, twistEnd;
                float radiusOffset, taperX, taperY, revolutions, skew;
            } p{};
            p.detail = vol->getDetail();
            p.curveP = vp.getPathParams().getCurveType();
            p.curveC = vp.getProfileParams().getCurveType();
            p.beginP = vp.getProfileParams().getBegin();
            p.endP = vp.getProfileParams().getEnd();
            p.hollow = vp.getProfileParams().getHollow();
            p.beginS = vp.getPathParams().getBegin();
            p.endS = vp.getPathParams().getEnd();
            p.scaleX = vp.getPathParams().getScaleX();
            p.scaleY = vp.getPathParams().getScaleY();
            p.shearX = vp.getPathParams().getShearX();
            p.shearY = vp.getPathParams().getShearY();
            p.twistBegin = vp.getPathParams().getTwistBegin();
            p.twistEnd = vp.getPathParams().getTwist();
            p.radiusOffset = vp.getPathParams().getRadiusOffset();
            p.taperX = vp.getPathParams().getTaperX();
            p.taperY = vp.getPathParams().getTaperY();
            p.revolutions = vp.getPathParams().getRevolutions();
            p.skew = vp.getPathParams().getSkew();
            key.asset = hashBytes128(&p, sizeof(p), 0x921d54a9eull);
        }

        if (rigged && skin)
        {
            key.bindShape = hashBytes128(&skin->mBindShapeMatrix, sizeof(skin->mBindShapeMatrix), 0xb14d54a9eull);
        }
        return key;
    }

    bool ensureFaceMeshSlice(llgeometry::gl46::GlMeshRuntime& rt,
                             VolumeEntry& entry,
                             S32 faceIdx,
                             LLFace* facep,
                             bool allowDiscretionaryUpload,
                             std::size_t& uploadsRemaining) noexcept
    {
        LLVOVolume* vobj = entry.volume;
        LLVolume* vol = vobj ? vobj->getVolume() : nullptr;
        if (!vobj || !vol || faceIdx >= vol->getNumVolumeFaces()) return false;

        FaceEntry& fe = entry.faces[faceIdx];
        const LLVolumeFace& vf = vol->getVolumeFace(faceIdx);
        if (vf.mNumVertices <= 0 || vf.mNumIndices <= 0 || (vf.mNumIndices % 3) != 0 ||
            !vf.mPositions || !vf.mNormals || !vf.mIndices)
        {
            return false;
        }
        if (vf.mNumVertices > 65536)
        {
            return false;
        }

        const bool rigged = faceIsRiggedNow(vobj, facep);
        const LLMeshSkinInfo* skin = rigged ? facep->mSkinInfo.get() : nullptr;
        if (rigged && (!skin || !vf.mWeights))
        {
            return false;
        }

        const LLTextureEntry* tep = vobj->getTE(faceIdx);
        const bool needOriginal = rigged && tep && (tep->getTexGen() == LLTextureEntry::TEX_GEN_PLANAR);
        const Key key = buildMeshKey(vobj, faceIdx, rigged, skin);
        const Serial rev = entry.contentRevision;

        if (fe.meshHandle && rt.store().contains(fe.meshHandle) &&
            fe.publishedMeshRev == rev &&
            fe.slice.schema.weighted == rigged &&
            fe.slice.schema.original == needOriginal &&
            fe.slice.vertices == Index(vf.mNumVertices) &&
            fe.slice.indices == Index(vf.mNumIndices))
        {
            return true;
        }

        if (!allowDiscretionaryUpload && uploadsRemaining == 0)
        {
            ++mCounters.deferredSliceUploads;
            return fe.meshHandle && rt.store().contains(fe.meshHandle);
        }

        if (!vf.mTangents)
        {
            vol->genTangents(faceIdx);
        }
        if (!vf.mTangents)
        {
            return false;
        }

        const S32 n = vf.mNumVertices;
        std::vector<float> positions(std::size_t(n) * 4u);
        std::vector<float> shading(std::size_t(n) * 12u);
        std::vector<float> weights;
        std::vector<float> original;

        if (rigged)
        {
            weights.resize(std::size_t(n) * 4u);
            if (needOriginal) original.resize(std::size_t(n) * 8u);
            const LLMatrix4a& bindVert = skin->mBindShapeMatrix;
            const LLMatrix4a& bindNorm = mBindNormals.resolve(bindVert);

            for (S32 i = 0; i < n; ++i)
            {
                LLVector4a pOut, nOut, tOut;
                bindVert.affineTransform(vf.mPositions[i], pOut);
                bindNorm.rotate(vf.mNormals[i], nOut);
                bindNorm.rotate(vf.mTangents[i], tOut);

                const float* pp = pOut.getF32ptr();
                const float* nn = nOut.getF32ptr();
                const float* tt = tOut.getF32ptr();
                const float* srcT = vf.mTangents[i].getF32ptr();
                const float* ww = vf.mWeights[i].getF32ptr();

                positions[4 * i + 0] = pp[0];
                positions[4 * i + 1] = pp[1];
                positions[4 * i + 2] = pp[2];
                positions[4 * i + 3] = 1.0f;

                shading[12 * i + 0] = nn[0];
                shading[12 * i + 1] = nn[1];
                shading[12 * i + 2] = nn[2];
                shading[12 * i + 3] = 0.0f;
                shading[12 * i + 4] = tt[0];
                shading[12 * i + 5] = tt[1];
                shading[12 * i + 6] = tt[2];
                shading[12 * i + 7] = srcT[3];
                shading[12 * i + 8] = vf.mTexCoords ? vf.mTexCoords[i].mV[0] : 0.0f;
                shading[12 * i + 9] = vf.mTexCoords ? vf.mTexCoords[i].mV[1] : 0.0f;
                shading[12 * i + 10] = 0.0f;
                shading[12 * i + 11] = 0.0f;

                // Validate non-zero influence sum; clamp degenerate zero-sum vertex cleanly to pelvis 1.0.
                float fracSum = 0.f;
                for (int c = 0; c < 4; ++c)
                {
                    float wv = std::isfinite(ww[c]) ? std::clamp(ww[c], 0.f, 255.9999f) : 0.f;
                    fracSum += (wv - std::floor(wv));
                    weights[4 * i + c] = wv;
                }
                if (!(fracSum > 0.f))
                {
                    weights[4 * i + 0] = 0.5f;
                    weights[4 * i + 1] = 0.5f;
                }

                if (needOriginal)
                {
                    const float* op = vf.mPositions[i].getF32ptr();
                    const float* on = vf.mNormals[i].getF32ptr();
                    original[8 * i + 0] = op[0];
                    original[8 * i + 1] = op[1];
                    original[8 * i + 2] = op[2];
                    original[8 * i + 3] = 1.0f;
                    original[8 * i + 4] = on[0];
                    original[8 * i + 5] = on[1];
                    original[8 * i + 6] = on[2];
                    original[8 * i + 7] = 0.0f;
                }
            }
        }
        else
        {
            for (S32 i = 0; i < n; ++i)
            {
                const float* pp = vf.mPositions[i].getF32ptr();
                const float* nn = vf.mNormals[i].getF32ptr();
                const float* tt = vf.mTangents[i].getF32ptr();

                positions[4 * i + 0] = pp[0];
                positions[4 * i + 1] = pp[1];
                positions[4 * i + 2] = pp[2];
                positions[4 * i + 3] = 1.0f;

                shading[12 * i + 0] = nn[0];
                shading[12 * i + 1] = nn[1];
                shading[12 * i + 2] = nn[2];
                shading[12 * i + 3] = 0.0f;
                shading[12 * i + 4] = tt[0];
                shading[12 * i + 5] = tt[1];
                shading[12 * i + 6] = tt[2];
                shading[12 * i + 7] = tt[3];
                shading[12 * i + 8] = vf.mTexCoords ? vf.mTexCoords[i].mV[0] : 0.0f;
                shading[12 * i + 9] = vf.mTexCoords ? vf.mTexCoords[i].mV[1] : 0.0f;
                shading[12 * i + 10] = 0.0f;
                shading[12 * i + 11] = 0.0f;
            }
        }

        const Source src{
            positions,
            shading,
            weights,
            std::span<const std::uint16_t>(vf.mIndices, std::size_t(vf.mNumIndices)),
            {},
            original};

        const auto prevUploads = rt.store().stats().uploads;
        std::optional<Slice> published;
        try
        {
            published = rt.store().put(
                key,
                rev,
                src,
                [&](const Slice& s, const PageBuffers& gpu)
                {
                    llgeometry::gl46::uploadMeshSliceToGl(s, gpu, src);
                });
        }
        catch (...)
        {
            return false;
        }
        if (!published)
        {
            return fe.meshHandle && rt.store().contains(fe.meshHandle);
        }

        if (rt.store().stats().uploads > prevUploads && uploadsRemaining > 0)
        {
            --uploadsRemaining;
        }
        if (fe.meshHandle && fe.meshHandle != published->handle && rt.store().contains(fe.meshHandle))
        {
            rt.store().remove(fe.meshHandle);
        }
        fe.meshHandle = published->handle;
        fe.slice = *published;
        fe.publishedMeshRev = rev;
        return true;
    }

    bool updateFaceLookAndBinding(llgeometry::gl46::GlMeshRuntime& rt,
                                  VolumeEntry& entry,
                                  S32 faceIdx,
                                  LLFace* facep,
                                  std::uint8_t regionSlot,
                                  const LLVector3& primaryLightRay) noexcept
    {
        LLVOVolume* vobj = entry.volume;
        const LLVolume* vol = vobj ? vobj->getVolume() : nullptr;
        const LLTextureEntry* tep = vobj ? vobj->getTE(faceIdx) : nullptr;
        if (!vobj || !vol || !facep || !tep || faceIdx >= vol->getNumVolumeFaces()) return false;

        FaceEntry& fe = entry.faces[faceIdx];
        const LLVolumeFace& vf = vol->getVolumeFace(faceIdx);
        const bool rigged = faceIsRiggedNow(vobj, facep);
        const auto* gltfMat = static_cast<const LLFetchedGLTFMaterial*>(tep->getGLTFRenderMaterial());
        const LLMaterial* legacyMat = gltfMat ? nullptr : tep->getMaterialParams().get();

        LookRecord look{};
        if (facep->mTextureMatrix)
        {
            const LLMatrix4& tm = *facep->mTextureMatrix;
            for (int c = 0; c < 4; ++c)
            {
                look.animation[c] = {tm.mMatrix[c][0], tm.mMatrix[c][1], tm.mMatrix[c][2], tm.mMatrix[c][3]};
            }
        }
        else
        {
            look.animation[0] = {1.f, 0.f, 0.f, 0.f};
            look.animation[1] = {0.f, 1.f, 0.f, 0.f};
            look.animation[2] = {0.f, 0.f, 1.f, 0.f};
            look.animation[3] = {0.f, 0.f, 0.f, 1.f};
        }

        std::uint32_t flags = 0;
        if (rigged) flags |= kLookRigged;
        if (tep->getTexGen() == LLTextureEntry::TEX_GEN_PLANAR) flags |= kLookPlanar;
        if (facep->isState(LLFace::TEXTURE_ANIM) && facep->mTextureMatrix != nullptr) flags |= kLookTexAnim;
        if (tep->getFullbright()) flags |= kLookFullbright;
        if (facep->hasMedia()) flags |= kLookHasMedia;

        const bool classicBump = (!gltfMat && !legacyMat && tep->getBumpmap() != 0);
        fe.hasClassicBump = classicBump;

        if (gltfMat)
        {
            flags |= kLookIsPbr;
            if (gltfMat->mDoubleSided) flags |= kLookDoubleSided;
            if (gltfMat->mAlphaMode == LLGLTFMaterial::ALPHA_MODE_MASK) flags |= kLookAlphaMask;
            if (gltfMat->mAlphaMode == LLGLTFMaterial::ALPHA_MODE_BLEND) flags |= kLookAlphaBlend;

            std::array<PbrChannelUv, 4> pbrUvs{};
            for (std::size_t ch = 0; ch < 4; ++ch)
            {
                const auto& tx = gltfMat->mTextureTransform[ch];
                pbrUvs[ch] = {tx.mScale.mV[0], tx.mScale.mV[1], tx.mRotation, tx.mOffset.mV[0], tx.mOffset.mV[1]};
            }
            packPbrTransforms(look, pbrUvs);
        }
        else
        {
            float s0 = 1.f, t0 = 1.f, o0 = 0.f, p0 = 0.f, r0 = 0.f;
            tep->getScale(&s0, &t0);
            tep->getOffset(&o0, &p0);
            tep->getRotation(&r0);
            std::uint32_t chMask = 1u;
            look.transform[0] = {s0, t0, o0, p0};
            float c0 = std::cos(r0), sn0 = std::sin(r0);
            float c1 = c0, sn1 = sn0, c2 = c0, sn2 = sn0;

            if (legacyMat)
            {
                flags |= kLookMultiUV;
                if (legacyMat->getDiffuseAlphaMode() == LLMaterial::DIFFUSE_ALPHA_MODE_MASK) flags |= kLookAlphaMask;
                if (legacyMat->getDiffuseAlphaMode() == LLMaterial::DIFFUSE_ALPHA_MODE_BLEND) flags |= kLookAlphaBlend;

                float nsx = 1.f, nsy = 1.f, nox = 0.f, noy = 0.f, nrot = 0.f;
                legacyMat->getNormalRepeat(nsx, nsy);
                legacyMat->getNormalOffset(nox, noy);
                nrot = legacyMat->getNormalRotation();
                c1 = std::cos(nrot);
                sn1 = std::sin(nrot);
                look.transform[1] = {nsx, nsy, nox, noy};
                chMask |= 2u;

                float ssx = 1.f, ssy = 1.f, sox = 0.f, soy = 0.f, srot = 0.f;
                legacyMat->getSpecularRepeat(ssx, ssy);
                legacyMat->getSpecularOffset(sox, soy);
                srot = legacyMat->getSpecularRotation();
                c2 = std::cos(srot);
                sn2 = std::sin(srot);
                look.transform[2] = {ssx, ssy, sox, soy};
                chMask |= 4u;
            }
            else
            {
                look.transform[1] = look.transform[0];
                look.transform[2] = look.transform[0];
            }

            if (classicBump)
            {
                BumpRefreshSignature sig{};
                sig.bumpCode = tep->getBumpmap();
                sig.scaleS = s0;
                sig.scaleT = t0;
                sig.rotation = r0;
                sig.lightRay[0] = primaryLightRay.mV[0];
                sig.lightRay[1] = primaryLightRay.mV[1];
                sig.lightRay[2] = primaryLightRay.mV[2];
                LLViewerTexture* diff = facep->getTexture(LLRender::DIFFUSE_MAP);
                if (diff && diff->hasGLTexture())
                {
                    S32 maxDim = llmax(diff->getWidth(), diff->getHeight());
                    const S32 d = diff->getDiscardLevel();
                    if (d > 0) maxDim <<= d;
                    sig.shiftedMaxDim = maxDim;
                }
                const LLDrawable* drw = facep->getDrawable();
                sig.isActive = drw && drw->isActive();
                if (sig.isActive)
                {
                    const LLQuaternion q(drw->getRenderMatrix());
                    std::memcpy(sig.activeQuat, q.mQ, sizeof(sig.activeQuat));
                }

                if (!fe.privateUv || !(fe.bumpSig == sig) || (entry.dirtyBits & kDirtyMesh) != 0)
                {
                    std::vector<float> uvPairs;
                    computeLegacyBumpUv1(vobj, facep, faceIdx, vf, rigged, primaryLightRay, uvPairs);
                    auto alloc = rt.privateUvs().publish(uvPairs, fe.privateUv, llgeometry::nextFenceSerial());
                    if (alloc)
                    {
                        fe.privateUv = *alloc;
                        fe.bumpSig = sig;
                    }
                }
            }
            else if (fe.privateUv)
            {
                rt.privateUvs().retire(*fe.privateUv, llgeometry::nextFenceSerial());
                fe.privateUv.reset();
            }

            const bool hasPrivUv = classicBump && fe.privateUv.has_value();
            if (hasPrivUv) flags |= kLookPrivateBumpUV;
            look.cosineMask = {c0, c1, c2, static_cast<float>(chMask)};
            look.sineBump = {sn0, sn1, sn2, hasPrivUv ? 1.0f : 0.0f};
        }

        // Exact RGBA8 tint, shininess-in-alpha, and glow byte packing matching LLFace::getGeometryVolume.
        LLColor4U tintColor;
        if (gltfMat)
        {
            tintColor = LLColor4U(LLColor4(gltfMat->mBaseColor));
        }
        else
        {
            tintColor = LLColor4U(tep->getColor());
            const bool inAlphaPool = (facep->getPoolType() == LLDrawPool::POOL_ALPHA);
            if (!inAlphaPool && (!legacyMat || legacyMat->getSpecularID().isNull()))
            {
                static constexpr float kShinyLut[4] = {0.f, 0.25f, 0.5f, 0.75f};
                tintColor.mV[3] = static_cast<U8>(kShinyLut[tep->getShiny() & 3] * 255.f);
            }
        }
        const U8 glowByte = static_cast<U8>(llclamp(static_cast<S32>(tep->getGlow() * 255.f), 0, 255));
        const LLColor4U glowColor(0, 0, 0, glowByte);

        std::uint32_t tintPacked = 0, glowPacked = 0;
        std::memcpy(&tintPacked, tintColor.mV, 4);
        std::memcpy(&glowPacked, glowColor.mV, 4);

        const float alphaCutoff = gltfMat
            ? ((gltfMat->mAlphaMode == LLGLTFMaterial::ALPHA_MODE_MASK) ? gltfMat->mAlphaCutoff : -1.f)
            : (legacyMat ? (legacyMat->getAlphaMaskCutoff() * (1.f / 255.f)) : 0.5f);
        const std::uint32_t seed = LLStochasticEngine::faceSeed(vobj->getID().mData, std::uint32_t(faceIdx), 0);

        look.packed = {
            tintPacked,
            glowPacked,
            flags,
            packLookRankMeta(fe.stochasticRank, static_cast<std::uint8_t>(faceIdx),
                             tep->getShiny(), tep->getBumpmap())};
        look.extra = {
            fe.privateUv ? fe.privateUv->offset : 0u,
            std::bit_cast<std::uint32_t>(alphaCutoff),
            seed,
            (entry.objectSerial & 0x00FFFFFFu) | (std::uint32_t(faceIdx & 0xFF) << 24)};

        if (!fe.lookSlot)
        {
            auto slot = rt.looks().acquire(look);
            if (!slot) return false;
            fe.lookSlot = *slot;
            ++fe.lookRevision;
        }
        else if (rt.looks().update(fe.lookSlot, look))
        {
            ++fe.lookRevision;
        }
        fe.lookReady = true;

        FaceBinding binding{};
        binding.slice = fe.slice;
        binding.placement = entry.placementSlot;
        binding.look = fe.lookSlot;
        binding.privateUvPage = fe.privateUv ? fe.privateUv->page : 0u;
        binding.privateUvOffset = fe.privateUv ? fe.privateUv->offset : 0u;
        binding.objectSerial = entry.objectSerial;
        binding.continuityEpoch = entry.continuityEpoch;
        binding.lookRevision = fe.lookRevision;
        binding.regionSlot = rigged ? 0u : regionSlot;
        binding.stochasticRank = fe.stochasticRank;
        std::memcpy(binding.tint, tintColor.mV, 4);
        std::memcpy(binding.glow, glowColor.mV, 4);
        binding.hasPrivateBumpUv = fe.privateUv.has_value();
        binding.valid = true;
        facep->setMeshBinding(binding);
        return true;
    }

    void releaseVolumeGpuResources(llgeometry::gl46::GlMeshRuntime* rt, VolumeEntry& entry) noexcept
    {
        detachGltfSubscriptions(entry);
        if (entry.hasLastAabb)
        {
            LLShadowDirtyFeed::pushBox(entry.lastAabb, LLShadowDirtyFeed::Cause::Edit);
            entry.hasLastAabb = false;
        }
        if (entry.volume && entry.volume->mDrawable.notNull())
        {
            const S32 n = entry.volume->mDrawable->getNumFaces();
            for (S32 i = 0; i < n; ++i)
            {
                if (LLFace* f = entry.volume->mDrawable->getFace(i))
                {
                    f->clearMeshBinding();
                }
            }
        }
        if (!rt) return;
        const Serial fence = llgeometry::nextFenceSerial();
        if (entry.placementSlot)
        {
            rt->placements().release(entry.placementSlot, fence);
            entry.placementSlot = {};
        }
        for (auto& fe : entry.faces)
        {
            if (fe.lookSlot)
            {
                rt->looks().release(fe.lookSlot, fence);
                fe.lookSlot = {};
            }
            if (fe.privateUv)
            {
                rt->privateUvs().retire(*fe.privateUv, fence);
                fe.privateUv.reset();
            }
            if (fe.meshHandle && rt->store().contains(fe.meshHandle))
            {
                rt->store().remove(fe.meshHandle);
                fe.meshHandle = {};
            }
        }
    }

    void processDirtyQueue(llgeometry::gl46::GlMeshRuntime& rt, bool newArrivalsOnly) noexcept
    {
        if (mDirtyQueue.empty()) return;

        const LLVector3 bumpLightRay = currentBumpPrimaryLightRay();
        std::size_t discretionaryUploads = kDiscretionarySliceUploadBudget;
        std::vector<LLVOVolume*> deferred;

        std::vector<LLVOVolume*> queue;
        queue.swap(mDirtyQueue);

        for (LLVOVolume* vobj : queue)
        {
            auto it = mVolumes.find(vobj);
            if (it == mVolumes.end()) continue;
            VolumeEntry& entry = it->second;
            entry.queuedDirty = false;

            if (newArrivalsOnly && !entry.isNewlyCreated)
            {
                // Mid-display nested views may only populate brand-new rows never read by an earlier view.
                deferred.push_back(vobj);
                entry.queuedDirty = true;
                continue;
            }

            if (!eligibleVolume(vobj))
            {
                releaseVolumeGpuResources(&rt, entry);
                mVolumes.erase(it);
                continue;
            }

            LLDrawable* drawable = vobj->mDrawable.get();
            const LLVolume* vol = vobj->getVolume();
            if (!drawable || !vol)
            {
                entry.ready = false;
                continue;
            }

            const S32 lod = vobj->getLOD();
            const S32 sculptLvl = vol->getSculptLevel();
            if (entry.lastLod != lod || entry.lastSculptLevel != sculptLvl)
            {
                if (entry.lastLod != -1)
                {
                    ++entry.contentRevision;
                }
                entry.lastLod = lod;
                entry.lastSculptLevel = sculptLvl;
                entry.dirtyBits |= (kDirtyMesh | kDirtyLook);
            }

            const S32 numFaces = std::min<S32>(drawable->getNumFaces(), vol->getNumVolumeFaces());
            if (numFaces <= 0)
            {
                entry.ready = false;
                continue;
            }

            if (S32(entry.faces.size()) != numFaces)
            {
                // Release trailing face slots if face count shrank across LOD/shape edit.
                const Serial fence = llgeometry::nextFenceSerial();
                for (std::size_t k = std::size_t(numFaces); k < entry.faces.size(); ++k)
                {
                    if (entry.faces[k].lookSlot) rt.looks().release(entry.faces[k].lookSlot, fence);
                    if (entry.faces[k].privateUv) rt.privateUvs().retire(*entry.faces[k].privateUv, fence);
                    if (entry.faces[k].meshHandle && rt.store().contains(entry.faces[k].meshHandle))
                    {
                        rt.store().remove(entry.faces[k].meshHandle);
                    }
                }
                entry.faces.resize(std::size_t(numFaces));
                ++entry.contentRevision;
                entry.dirtyBits |= (kDirtyMesh | kDirtyLook);
            }

            // H13: Current Placement ALWAYS applies immediately, independent of slice upload budgets.
            std::uint8_t regionSlot = 0;
            if (!updateVolumePlacement(rt, entry, regionSlot))
            {
                entry.ready = false;
                deferred.push_back(vobj);
                entry.queuedDirty = true;
                continue;
            }

            refreshGltfSubscriptions(entry);
            recomputeObjectStochasticRanks(entry);

            const bool urgent = (resolveVolumeActor(vobj) != nullptr) ||
                                drawable->isActive() ||
                                entry.ready;

            bool allFacesReady = true;
            for (S32 f = 0; f < numFaces; ++f)
            {
                LLFace* facep = drawable->getFace(f);
                if (!facep)
                {
                    allFacesReady = false;
                    continue;
                }
                if (!ensureFaceMeshSlice(rt, entry, f, facep, urgent, discretionaryUploads) ||
                    !updateFaceLookAndBinding(rt, entry, f, facep, regionSlot, bumpLightRay))
                {
                    facep->clearMeshBinding();
                    allFacesReady = false;
                }
                else
                {
                    rt.store().touch(entry.faces[f].meshHandle, llgeometry::nextFenceSerial());
                }
            }

            entry.ready = allFacesReady;
            entry.isNewlyCreated = false;
            if (allFacesReady)
            {
                entry.dirtyBits = kDirtyNone;
            }
            else
            {
                // Keep incomplete volume whole on previous/fallback path and retry next display.
                for (S32 f = 0; f < numFaces; ++f)
                {
                    if (LLFace* facep = drawable->getFace(f))
                    {
                        facep->clearMeshBinding();
                    }
                }
                deferred.push_back(vobj);
                entry.queuedDirty = true;
            }
        }

        for (LLVOVolume* v : deferred)
        {
            mDirtyQueue.push_back(v);
        }
    }

    // 5C-2, Q04 & H16: Whole-wearer / whole-animesh atomic readiness gate across ALL passes.
    // Includes rigid (unrigged) attachments worn on the avatar so decals/attachments never mix producers.
    void evaluateActors() noexcept
    {
        mActorReady.clear();
        std::unordered_map<const LLVOAvatar*, std::vector<const VolumeEntry*>> byActor;

        std::uint64_t readyVolumes = 0;
        std::uint64_t readyStatic = 0;

        for (const auto& kv : mVolumes)
        {
            const VolumeEntry& entry = kv.second;
            if (entry.ready) ++readyVolumes;
            if (const LLVOAvatar* actor = resolveVolumeActor(entry.volume))
            {
                byActor[actor].push_back(&entry);
            }
            else if (entry.ready)
            {
                ++readyStatic;
            }
        }

        std::uint64_t readyActors = 0;
        for (const auto& kv : byActor)
        {
            const LLVOAvatar* actor = kv.first;
            if (!actor || actor->isDead())
            {
                ++mCounters.pose.missingActor;
                mActorReady[actor] = false;
                continue;
            }

            bool ok = true;
            for (const VolumeEntry* entry : kv.second)
            {
                if (!entry->ready || !entry->volume || !entry->volume->mDrawable.notNull())
                {
                    ok = false;
                    break;
                }
                LLDrawable* drw = entry->volume->mDrawable.get();
                const S32 nf = drw->getNumFaces();
                for (S32 f = 0; f < nf; ++f)
                {
                    const LLFace* facep = drw->getFace(f);
                    if (!facep || !faceIsRiggedNow(entry->volume, facep)) continue;
                    const LLMeshSkinInfo* skin = facep->mSkinInfo.get();
                    if (!skin)
                    {
                        ++mCounters.pose.missingSkin;
                        ok = false;
                        break;
                    }
                    auto* mutableActor = const_cast<LLVOAvatar*>(actor);
                    const auto& palette = mutableActor->updateSkinInfoMatrixPalette(skin);
                    const std::size_t joints = palette.mMatrixPalette.size();
                    if (joints == 0 || joints > LL_MAX_JOINTS_PER_MESH_OBJECT ||
                        palette.mGLMp.size() != joints * 12)
                    {
                        ++mCounters.pose.emptyJoints;
                        ok = false;
                        break;
                    }
                    for (float v : palette.mGLMp)
                    {
                        if (!std::isfinite(v))
                        {
                            ++mCounters.pose.nonfiniteTransform;
                            ok = false;
                            break;
                        }
                    }
                    if (!ok) break;
                    ++mCounters.pose.verifiedVisits;
                }
                if (!ok) break;
            }

            mActorReady[actor] = ok;
            if (ok) ++readyActors;
        }

        mCounters.registeredVolumes = mVolumes.size();
        mCounters.readyVolumes = readyVolumes;
        mCounters.readyStaticVolumes = readyStatic;
        mCounters.readyRiggedActors = readyActors;
    }

public:
    void resetAll() noexcept
    {
        auto* rt = llgeometry::meshRuntime();
        for (auto& kv : mVolumes)
        {
            releaseVolumeGpuResources(rt, kv.second);
        }
        mVolumes.clear();
        mDirtyQueue.clear();
        mGltfAssetSubscribers.clear();
        mGltfPtrSubscribers.clear();
        mRegionSlots.clear();
        mSlotRegions.fill(nullptr);
        mActorReady.clear();
        mHasBumpLightRay = false;
        mInOuterDisplayPrepared = false;
    }

    void markVolume(LLVOVolume* volume, std::uint32_t bits) noexcept
    {
        if (!onMainThread() || !volume || volume->isDead()) return;
        if (!eligibleVolume(volume)) return;
        auto [it, inserted] = mVolumes.try_emplace(volume);
        if (inserted)
        {
            it->second.volume = volume;
            it->second.objectSerial = nextObjectSerial();
            it->second.dirtyBits = kDirtyAll;
            it->second.isNewlyCreated = true;
        }
        enqueueDirty(it->second, bits);
    }

    void removeVolume(LLVOVolume* volume) noexcept
    {
        if (!onMainThread() || !volume) return;
        auto it = mVolumes.find(volume);
        if (it == mVolumes.end()) return;
        releaseVolumeGpuResources(llgeometry::meshRuntime(), it->second);
        mVolumes.erase(it);
    }

    void markFace(LLFace* face, std::uint32_t bits) noexcept
    {
        if (!onMainThread() || !face) return;
        LLViewerObject* obj = face->getViewerObject();
        if (!obj || obj->isDead() || obj->getPCode() != LL_PCODE_VOLUME) return;
        markVolume(static_cast<LLVOVolume*>(obj), bits);
    }

    void onMediaNotification(LLFace* face) noexcept
    {
        if (!onMainThread() || !face) return;
        ++mCounters.mediaNotifications;
        markFace(face, kDirtyLook | kDirtyMedia);
    }

    void onVolumeMediaNotification(LLVOVolume* volume) noexcept
    {
        if (!onMainThread() || !volume) return;
        ++mCounters.mediaNotifications;
        markVolume(volume, kDirtyLook | kDirtyMedia);
    }

    void onGltfAssetResolved(const LLUUID& assetId) noexcept
    {
        if (!onMainThread() || assetId.isNull()) return;
        auto it = mGltfAssetSubscribers.find(assetId);
        if (it == mGltfAssetSubscribers.end()) return;
        ++mCounters.gltfBaseNotifications;
        for (LLVOVolume* v : it->second)
        {
            if (v && !v->isDead())
            {
                auto vit = mVolumes.find(v);
                if (vit != mVolumes.end())
                {
                    enqueueDirty(vit->second, kDirtyLook | kDirtyMaterial);
                }
            }
        }
    }

    void onGltfPtrChanged(const LLGLTFMaterial* mat) noexcept
    {
        if (!onMainThread() || !mat) return;
        auto it = mGltfPtrSubscribers.find(mat);
        if (it == mGltfPtrSubscribers.end()) return;
        ++mCounters.gltfBaseNotifications;
        for (LLVOVolume* v : it->second)
        {
            if (v && !v->isDead())
            {
                auto vit = mVolumes.find(v);
                if (vit != mVolumes.end())
                {
                    enqueueDirty(vit->second, kDirtyLook | kDirtyMaterial);
                }
            }
        }
    }

    void onAgentShift(const LLVector3& offset) noexcept
    {
        if (!onMainThread()) return;
        for (auto& kv : mVolumes)
        {
            VolumeEntry& e = kv.second;
            ++e.continuityEpoch;
            if (e.hasLastAabb)
            {
                for (int k = 0; k < 3; ++k)
                {
                    e.lastAabb.lo[k] += offset.mV[k];
                    e.lastAabb.hi[k] += offset.mV[k];
                }
            }
            if (e.lastAgentSpace)
            {
                enqueueDirty(e, kDirtyPlacement);
            }
        }
    }

    void prepareOuterDisplay() noexcept
    {
        if (!onMainThread()) return;
        auto* rt = llgeometry::meshRuntime();
        if (!rt) return;

        mInOuterDisplayPrepared = true;
        rebuildRegionSlots();

        // H6: If sky primary bump light ray shifted, refresh classic bump faces.
        const LLVector3 curRay = currentBumpPrimaryLightRay();
        if (!mHasBumpLightRay || (curRay - mLastBumpLightRay).lengthSquared() > 1e-10f)
        {
            mLastBumpLightRay = curRay;
            mHasBumpLightRay = true;
            for (auto& kv : mVolumes)
            {
                for (const auto& fe : kv.second.faces)
                {
                    if (fe.hasClassicBump)
                    {
                        enqueueDirty(kv.second, kDirtyLook);
                        break;
                    }
                }
            }
        }

        // Also catch active moving bridges whose renderMatrix moved without calling updateRelativeXform!
        for (auto& kv : mVolumes)
        {
            LLVOVolume* v = kv.second.volume;
            if (v && !v->isDead() && v->mDrawable.notNull() && v->mDrawable->isActive())
            {
                enqueueDirty(kv.second, kDirtyPlacement);
            }
        }

        processDirtyQueue(*rt, /*newArrivalsOnly=*/false);
        evaluateActors();
        rt->flushTablesBeforeFirstView(/*allowCurrentReserve=*/true);
    }

    void syncDirtyImmediate() noexcept
    {
        if (!onMainThread() || mDirtyQueue.empty()) return;
        auto* rt = llgeometry::meshRuntime();
        if (!rt) return;
        if (mRegionSlots.empty())
        {
            rebuildRegionSlots();
        }
        if (!mHasBumpLightRay)
        {
            mLastBumpLightRay = currentBumpPrimaryLightRay();
            mHasBumpLightRay = true;
        }
        processDirtyQueue(*rt, /*newArrivalsOnly=*/false);
        evaluateActors();
        rt->flushTablesBeforeFirstView(/*allowCurrentReserve=*/true);
    }

    bool resortAlphaGroupInPlace(LLSpatialGroup* group) const noexcept
    {
        if (!group || group->isDead() || !llgeometry::meshRuntime()) return false;
        auto mapIt = group->mDrawMap.find(LLRenderPass::PASS_ALPHA);
        if (mapIt == group->mDrawMap.end()) return true;
        auto& vec = mapIt->second;
        if (vec.size() <= 1) return true;

        for (const auto& di : vec)
        {
            if (di.isNull() || !di->mMeshBinding.valid || di->mAvatar.notNull())
            {
                return false;
            }
        }

        // Collect live unrigged faces in this group whose current mDrawInfo belongs to PASS_ALPHA.
        std::unordered_map<const LLDrawInfo*, LLFace*> drawToFace;
        drawToFace.reserve(vec.size() * 2u);
        for (auto it = group->getDataBegin(); it != group->getDataEnd(); ++it)
        {
            LLDrawable* drw = (LLDrawable*)((*it)->getDrawable());
            if (!drw || drw->isDead()) continue;
            const S32 nf = drw->getNumFaces();
            for (S32 f = 0; f < nf; ++f)
            {
                LLFace* facep = drw->getFace(f);
                if (facep && facep->mDrawInfo)
                {
                    drawToFace[facep->mDrawInfo] = facep;
                }
            }
        }

        struct RankedDraw
        {
            LLFace* face{};
            LLPointer<LLDrawInfo> draw;
        };
        std::vector<RankedDraw> items;
        items.reserve(vec.size());
        for (const auto& di : vec)
        {
            auto fit = drawToFace.find(di.get());
            if (fit == drawToFace.end() || !fit->second)
            {
                return false;
            }
            items.push_back(RankedDraw{fit->second, di});
        }

        LLFace::CompareDistanceGreater cmp;
        std::stable_sort(items.begin(), items.end(),
                         [&](const RankedDraw& a, const RankedDraw& b) { return cmp(a.face, b.face); });
        for (std::size_t idx = 0; idx < items.size(); ++idx)
        {
            vec[idx] = std::move(items[idx].draw);
        }
        group->mLastUpdateViewAngle = group->mViewAngle;
        return true;
    }

    void syncNestedNewArrivals() noexcept
    {
        if (!onMainThread() || !mInOuterDisplayPrepared || mDirtyQueue.empty()) return;
        auto* rt = llgeometry::meshRuntime();
        if (!rt) return;
        processDirtyQueue(*rt, /*newArrivalsOnly=*/true);
        evaluateActors();
        rt->flushTablesBeforeFirstView(/*allowCurrentReserve=*/true);
    }

    bool isActorReady(const LLVOAvatar* actor) const noexcept
    {
        if (!actor) return true;
        auto it = mActorReady.find(actor);
        return it != mActorReady.end() && it->second;
    }

    bool isVolumeReady(const LLVOVolume* volume) const noexcept
    {
        if (!volume) return false;
        auto it = mVolumes.find(volume);
        if (it == mVolumes.end() || !it->second.ready) return false;
        if (const LLVOAvatar* actor = resolveVolumeActor(volume))
        {
            return isActorReady(actor);
        }
        return true;
    }

    std::uint8_t regionSlot(const LLViewerRegion* region) const noexcept
    {
        if (!region) return 0;
        auto it = mRegionSlots.find(region);
        return it != mRegionSlots.end() ? it->second : 0;
    }

    void fillViewBlock(MeshViewBlock& out,
                       const float* cameraViewColMajor16,
                       const float* projectionColMajor16,
                       float shadowTargetWidth,
                       float nearClip,
                       float minimumAlpha,
                       float highlightChannel) const noexcept
    {
        out = {};
        const glm::mat4 glmView = cameraViewColMajor16 ? glm::make_mat4(cameraViewColMajor16) : glm::mat4(1.0f);
        const glm::mat4 glmProj = projectionColMajor16 ? glm::make_mat4(projectionColMajor16) : glm::mat4(1.0f);

        auto storeMat4 = [](Vec4f dst[4], const glm::mat4& m) noexcept
        {
            const float* p = glm::value_ptr(m);
            for (int c = 0; c < 4; ++c)
            {
                dst[c] = {p[c * 4 + 0], p[c * 4 + 1], p[c * 4 + 2], p[c * 4 + 3]};
            }
        };
        auto storeNormal3 = [](Vec4f dst[3], const glm::mat4& mv) noexcept
        {
            // Match LLRender::syncMatrices() bit-for-bit: glm::transpose(glm::inverse(mv)).
            const glm::mat4 invMv = glm::inverse(mv);
            const glm::mat4 normal4 = glm::transpose(invMv);
            const float* p = glm::value_ptr(normal4);
            for (int c = 0; c < 3; ++c)
            {
                dst[c] = {p[c * 4 + 0], p[c * 4 + 1], p[c * 4 + 2], 0.f};
            }
        };

        storeMat4(out.projection, glmProj);

        // Slot 0: agent-space camera view (used by rigged and active-bridge objects)
        const glm::mat4 agentCombined = glmProj * glmView;
        storeMat4(&out.regionModelView[0], glmView);
        storeMat4(&out.regionCombined[0], agentCombined);
        storeNormal3(&out.regionNormal[0], glmView);

        // Slots 1..15: exact LLRender::multMatrix(region->mRenderMatrix) + syncMatrices() MVP & normal
        for (std::size_t s = 1; s < kMaxViewRegions; ++s)
        {
            const LLViewerRegion* region = mSlotRegions[s];
            glm::mat4 regionMv = glmView;
            if (region)
            {
                regionMv = glmView * glm::make_mat4(reinterpret_cast<const float*>(region->mRenderMatrix.mMatrix));
            }
            const glm::mat4 regionMvp = glmProj * regionMv;
            storeMat4(&out.regionModelView[s * 4u], regionMv);
            storeMat4(&out.regionCombined[s * 4u], regionMvp);
            storeNormal3(&out.regionNormal[s * 3u], regionMv);
        }

        const auto* rt = llgeometry::meshRuntime();
        out.viewMeta = {rt ? rt->displaySerial() : 0u, 0u, 0u, 0u};
        out.viewParams = {shadowTargetWidth, nearClip, minimumAlpha, highlightChannel};
    }

    SceneCounters stats() const noexcept { return mCounters; }
};

SceneManager& manager() noexcept
{
    static SceneManager sInstance;
    return sInstance;
}
} // namespace

void reset() noexcept
{
    manager().resetAll();
}

bool eligibleVolume(const LLVOVolume* volume) noexcept
{
    if (!volume || volume->isDead() || !volume->getVolume()) return false;
    if (volume->isFlexible() || volume->isHUDAttachment() || volume->mGLTFAsset != nullptr) return false;
    const LLDrawable* drawable = volume->mDrawable.get();
    if (!drawable || drawable->isDead() || drawable->isState(LLDrawable::FORCE_INVISIBLE)) return false;
    return true;
}

void registerOrMarkVolume(LLVOVolume* volume, std::uint32_t dirtyBits) noexcept
{
    manager().markVolume(volume, dirtyBits);
}

void unregisterVolume(LLVOVolume* volume) noexcept
{
    manager().removeVolume(volume);
}

void notifyVolumeTransformChanged(LLVOVolume* volume) noexcept
{
    manager().markVolume(volume, kDirtyPlacement);
}

void notifyVolumeMediaChanged(LLVOVolume* volume) noexcept
{
    manager().onVolumeMediaNotification(volume);
}

void notifyFaceDirty(LLFace* face, std::uint32_t dirtyBits) noexcept
{
    manager().markFace(face, dirtyBits);
}

void notifyFaceMediaChanged(LLFace* face) noexcept
{
    manager().onMediaNotification(face);
}

void notifyFaceDestroyed(LLFace* face) noexcept
{
    if (face)
    {
        face->clearMeshBinding();
    }
}

void notifyGltfBaseResolved(const LLUUID& materialAssetId) noexcept
{
    manager().onGltfAssetResolved(materialAssetId);
}

void notifyGltfMaterialInstanceChanged(const LLGLTFMaterial* material) noexcept
{
    manager().onGltfPtrChanged(material);
}

void noteAgentShift(const LLVector3& offset) noexcept
{
    manager().onAgentShift(offset);
}

void prepareDisplay() noexcept
{
    manager().prepareOuterDisplay();
}

void syncNewArrivalsBeforeView() noexcept
{
    manager().syncNestedNewArrivals();
}

void syncDirtyNow() noexcept
{
    manager().syncDirtyImmediate();
}

bool tryResortVolumeAlphaGroupInPlace(LLSpatialGroup* group) noexcept
{
    return manager().resortAlphaGroupInPlace(group);
}

bool actorReadyForMeshStore(const LLVOAvatar* actor) noexcept
{
    return manager().isActorReady(actor);
}

bool volumeReadyForMeshStore(const LLVOVolume* volume) noexcept
{
    return manager().isVolumeReady(volume);
}

std::uint8_t regionSlotFor(const LLViewerRegion* region) noexcept
{
    return manager().regionSlot(region);
}

void populateViewBlock(render::mesh_records::MeshViewBlock& out,
                       const float* cameraViewColMajor16,
                       const float* projectionColMajor16,
                       float shadowTargetWidth,
                       float nearClip,
                       float minimumAlpha,
                       float highlightChannel) noexcept
{
    manager().fillViewBlock(out, cameraViewColMajor16, projectionColMajor16,
                            shadowTargetWidth, nearClip, minimumAlpha, highlightChannel);
}

SceneCounters counters() noexcept
{
    return manager().stats();
}

#endif // LL_HAS_GL46_DEVICE
} // namespace llmeshscene
