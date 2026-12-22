// SPDX-License-Identifier: GPL-3.0-or-later
#include "llviewerprecompiledheaders.h"

#include "llmeshscene.h"

#include "llapp.h"
#include "lldrawable.h"
#include "lldrawpool.h"
#include "lldrawpoolbump.h"
#include "llface.h"
#include "llfetchedgltfmaterial.h"
#include "llgeometrydevice.h"
#include "llmaterial.h"
#include "llmeshdraw.h"
#include "llmeshgl46.h"
#include "llmodel.h"
#include "llshadowdirtyfeed.h"
#include "llskinningutil.h"
#include "llsky.h"
#include "llspatialpartition.h"
#include "llstochasticlayerrank.h"
#include "llstochasticstate.h"
#include "lltextureentry.h"
#include "llthread.h"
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
#include <limits>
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
void prepareGroupVolumes(LLSpatialGroup*) noexcept {}
void syncNewArrivalsBeforeView() noexcept {}
bool tryResortVolumeAlphaGroupInPlace(LLSpatialGroup*) noexcept { return false; }
bool eligibleVolume(const LLVOVolume*) noexcept { return false; }
bool actorReadyForMeshStore(const LLVOAvatar*) noexcept { return false; }
bool volumeReadyForMeshStore(const LLVOVolume*) noexcept { return false; }
std::uint8_t regionSlotFor(const LLViewerRegion*) noexcept { return 0; }
void populateViewBlock(render::mesh_records::MeshViewBlock&, const float*, const float*, float) noexcept {}
SceneCounters counters() noexcept { return {}; }
#else

namespace
{
using namespace render;
using namespace render::mesh;
using namespace render::mesh_records;
using namespace render::slabs;

inline constexpr Serial kCanonicalSliceRevision = 1u;

// Padding-free field-wise 128-bit SplitMix/FNV-style streaming digest (F7).
struct Hasher128
{
    std::uint64_t h1;
    std::uint64_t h2;

    explicit constexpr Hasher128(std::uint64_t seed) noexcept
        : h1(0xcbf29ce484222325ull ^ seed),
          h2(0x84222325cbf29ce4ull ^ (seed * 0x9e3779b97f4a7c15ull))
    {
    }

    void addBytes(const void* data, std::size_t len) noexcept
    {
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        for (std::size_t i = 0; i < len; ++i)
        {
            h1 = (h1 ^ bytes[i]) * 0x100000001b3ull;
            h2 = (h2 ^ (std::uint64_t(bytes[i]) + 0x9e3779b97f4a7c15ull + (h1 << 6) + (h1 >> 2))) * 0x100000001b3ull;
        }
    }

    void addFloat(float v) noexcept
    {
        // Canonicalize -0.0f to +0.0f so equivalent floats hash identically.
        const float clean = (v == 0.f) ? 0.f : v;
        std::uint32_t bits = 0;
        std::memcpy(&bits, &clean, sizeof(bits));
        addBytes(&bits, sizeof(bits));
    }

    template<class T>
    void addScalar(const T& v) noexcept
    {
        static_assert(std::is_integral_v<T> || std::is_enum_v<T>);
        addBytes(&v, sizeof(v));
    }

    AssetId finish() const noexcept
    {
        auto mix = [](std::uint64_t z) noexcept
        {
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
            return z ^ (z >> 31);
        };
        const std::uint64_t f1 = mix(h1);
        const std::uint64_t f2 = mix(h2);
        AssetId out{};
        std::memcpy(out.data(), &f1, 8);
        std::memcpy(out.data() + 8, &f2, 8);
        return out;
    }
};

struct PbrChannelUv
{
    float scaleX{1.f}, scaleY{1.f}, rotation{0.f}, offsetX{0.f}, offsetY{0.f};
};

void packPbrTransforms(LookRecord& look, const std::array<PbrChannelUv, 4>& ch) noexcept
{
    look.cosineMask = {ch[0].scaleX, ch[0].scaleY, ch[0].rotation, ch[1].rotation};
    look.sineBump   = {ch[2].rotation, ch[3].rotation, ch[3].offsetX, ch[3].offsetY};
    look.transform[0] = {ch[0].offsetX, ch[0].offsetY, ch[1].scaleX, ch[1].scaleY};
    look.transform[1] = {ch[1].offsetX, ch[1].offsetY, ch[2].scaleX, ch[2].scaleY};
    look.transform[2] = {ch[2].offsetX, ch[2].offsetY, ch[3].scaleX, ch[3].scaleY};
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
        // Match LLFace::BindShapeNormals for scaled and sheared bind shapes.
        // LLMatrix4::invert assumes an orthonormal transform.
        const auto normal = glm::transpose(glm::inverse(glm::make_mat4(shape.getF32ptr())));
        rows[slot].normal.loadu(glm::value_ptr(normal));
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

    bool equals(const BumpRefreshSignature& o) const noexcept
    {
        return bumpCode == o.bumpCode &&
               shiftedMaxDim == o.shiftedMaxDim &&
               scaleS == o.scaleS &&
               scaleT == o.scaleT &&
               rotation == o.rotation &&
               lightRay[0] == o.lightRay[0] &&
               lightRay[1] == o.lightRay[1] &&
               lightRay[2] == o.lightRay[2] &&
               isActive == o.isActive &&
               (!isActive || (activeQuat[0] == o.activeQuat[0] &&
                              activeQuat[1] == o.activeQuat[1] &&
                              activeQuat[2] == o.activeQuat[2] &&
                              activeQuat[3] == o.activeQuat[3]));
    }
};

using PrivateUvAlloc = render::slabs::PrivateUvPool<llgeometry::gl46::GlSlabBackend>::Allocation;

struct FaceEntry
{
    Handle meshHandle{};
    Key meshKey{};
    Schema meshSchema{};
    Slice slice{};
    RowSlot lookSlot{};
    std::optional<PrivateUvAlloc> privateUv{};
    BumpRefreshSignature bumpSig{};
    FaceBinding pendingBinding{};
    std::uint64_t lookRevision{1};
    std::uint8_t stochasticRank{};
    bool hasClassicBump{};
    bool lookReady{};
};

// A candidate owns one store reference until the complete volume can be
// published. A delayed second face must never displace the first live one.
struct CandidateMesh
{
    Key key{};
    Slice slice{};
};

struct LookDraft
{
    FaceEntry face;
    LookRecord row{};
};

struct VolumeEntry
{
    LLVOVolume* volume{};
    const LLVOAvatar* cachedActor{};
    std::uint32_t objectSerial{};
    std::uint32_t continuityEpoch{1};
    RowSlot placementSlot{};
    LLMatrix4 lastPublishedModel{};
    LLVector3 lastPublishedScale{1.f, 1.f, 1.f};
    bool hasPublishedModel{};
    bool exclusivelySkinned{};
    bool lastAgentSpace{};
    std::uint8_t lastRegionSlot{};
    llprojectorpool::Aabb lastAabb{};
    bool hasLastAabb{};
    std::uint32_t dirtyBits{kDirtyAll};
    std::optional<std::uint32_t> lastFailedDisplay;
    bool permanentGeometryFallback{false};
    bool queuedDirty{};
    bool queuedNewArrival{};
    bool isNewlyCreated{true};
    bool stagedComplete{};
    bool ready{};
    std::int32_t lastLod{-1};
    std::int32_t lastSculptLevel{-2};
    std::vector<LLUUID> baseAssetIds;
    std::vector<const LLGLTFMaterial*> baseMaterialPtrs;
    std::vector<FaceEntry> faces;
    std::vector<CandidateMesh> candidates;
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
    return facep->isState(LLFace::RIGGED) && facep->mSkinInfo.notNull() && facep->mAvatar != nullptr;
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
    std::unordered_map<const LLVOVolume*, VolumeEntry> mVolumes;
    std::vector<LLVOVolume*> mDirtyQueue;
    std::vector<LLVOVolume*> mNewArrivals;
    std::unordered_set<LLVOVolume*> mResidentTransitions;
    std::vector<LLVOVolume*> mDeferredNextDisplay;
    std::unordered_map<LLUUID, std::unordered_set<LLVOVolume*>> mGltfAssetSubscribers;
    std::unordered_map<const LLGLTFMaterial*, std::unordered_set<LLVOVolume*>> mGltfPtrSubscribers;
    std::unordered_map<const LLViewerRegion*, std::uint8_t> mRegionSlots;
    std::array<const LLViewerRegion*, kMaxViewRegions> mSlotRegions{};
    std::unordered_map<const LLVOAvatar*, std::unordered_set<LLVOVolume*>> mActorVolumes;
    std::unordered_set<const LLVOAvatar*> mDirtyActors;
    std::unordered_map<const LLVOAvatar*, bool> mActorReady;
    BindNormalsCache mBindNormals;
    LLVector3 mLastBumpLightRay{0.f, 0.f, 0.f};
    bool mHasBumpLightRay{false};
    std::uint32_t mNextObjectSerial{1};
    bool mInOuterDisplayPrepared{false};
    bool mProcessingPlacement{false};
    DisplaySliceBudget mBudget;
    std::size_t mReadyVolumeCount{0};
    std::size_t mReadyStaticVolumeCount{0};
    std::size_t mReadyActorCount{0};
    SceneCounters mCounters{};

    std::uint32_t nextObjectSerial() noexcept
    {
        std::uint32_t s = mNextObjectSerial++;
        if ((s & 0x00FFFFFFu) == 0)
        {
            s = mNextObjectSerial++;
        }
        return s & 0x00FFFFFFu;
    }

    void syncActorAssociation(VolumeEntry& entry, const LLVOAvatar* newActor) noexcept
    {
        if (entry.cachedActor == newActor)
        {
            return;
        }
        if (entry.cachedActor)
        {
            if (entry.ready && mReadyStaticVolumeCount > 0)
            {
                // Was previously counted as actor-bound, not static
            }
            auto it = mActorVolumes.find(entry.cachedActor);
            if (it != mActorVolumes.end())
            {
                it->second.erase(entry.volume);
                if (it->second.empty())
                {
                    mActorVolumes.erase(it);
                }
            }
            mDirtyActors.insert(entry.cachedActor);
        }
        else if (newActor && entry.ready && mReadyStaticVolumeCount > 0)
        {
            --mReadyStaticVolumeCount;
        }

        if (!newActor && entry.cachedActor && entry.ready)
        {
            ++mReadyStaticVolumeCount;
        }

        entry.cachedActor = newActor;
        if (newActor)
        {
            mActorVolumes[newActor].insert(entry.volume);
            mDirtyActors.insert(newActor);
        }
    }

    void setEntryReadyState(VolumeEntry& entry, bool nowReady) noexcept
    {
        if (entry.ready == nowReady)
        {
            return;
        }
        if (nowReady)
        {
            ++mReadyVolumeCount;
            if (!entry.cachedActor) ++mReadyStaticVolumeCount;
        }
        else
        {
            if (mReadyVolumeCount > 0) --mReadyVolumeCount;
            if (!entry.cachedActor && mReadyStaticVolumeCount > 0) --mReadyStaticVolumeCount;
        }
        entry.ready = nowReady;
        if (entry.cachedActor)
        {
            mDirtyActors.insert(entry.cachedActor);
        }
    }

    void enqueueDirty(VolumeEntry& entry, std::uint32_t bits) noexcept
    {
        if ((bits & kDirtyMesh) != 0)
        {
            entry.permanentGeometryFallback = false;
        }
        entry.dirtyBits |= bits;
        if (entry.permanentGeometryFallback && (entry.dirtyBits & kDirtyMesh) == 0)
        {
            return;
        }
        if (!entry.queuedDirty)
        {
            entry.queuedDirty = true;
            mDirtyQueue.push_back(entry.volume);
        }
        if (entry.isNewlyCreated && mInOuterDisplayPrepared && !entry.queuedNewArrival)
        {
            entry.queuedNewArrival = true;
            mNewArrivals.push_back(entry.volume);
        }
    }

    // LLVolumeFace::createTangents also normalizes the accumulated triangle
    // normals. Planar texgen uses their length AND tests |Nx| against 0.5.
    // Do the same once on the copy, even if a standard-mapped prim first
    // admits this shared slice. Already prepared creator normals stay exact.
    static LLVector4a meshSourceNormal(const LLVolumeFace& vf, S32 i) noexcept
    {
        LLVector4a normal = vf.mNormals[i];
        if (!normal.isFinite3()) return LLVector4a(0.f, 0.f, 1.f);
        if (!vf.mTangents)
        {
            const F32 length2 = normal.dot3(normal).getF32();
            if (!(length2 >= std::numeric_limits<F32>::min()) || !std::isfinite(length2))
                return LLVector4a(0.f, 0.f, 1.f);
            normal.normalize3fast();
        }
        return normal;
    }

    // Pure, bounds-checked, NaN-safe local tangent computation so llmeshscene never calls
    // LLVolume::genTangents() (which lacks index bounds checks and mutates zero-length pole
    // normals in place to -NaN via unchecked normalize3fast()).
    static void computeSafeLocalTangents(const LLVolumeFace& vf, std::vector<float>& outTangents4) noexcept
    {
        const S32 n = vf.mNumVertices;
        outTangents4.assign(std::size_t(n) * 4u, 0.f);
        for (S32 i = 0; i < n; ++i)
        {
            outTangents4[std::size_t(i) * 4u + 2] = 1.f;
            outTangents4[std::size_t(i) * 4u + 3] = 1.f;
        }
        if (n <= 0 || vf.mNumIndices < 3 || !vf.mPositions || !vf.mNormals || !vf.mTexCoords || !vf.mIndices)
        {
            return;
        }

        std::vector<float> tan1(std::size_t(n) * 3u, 0.f);
        std::vector<float> tan2(std::size_t(n) * 3u, 0.f);
        const S32 triCount = vf.mNumIndices / 3;

        for (S32 t = 0; t < triCount; ++t)
        {
            const std::uint32_t i1 = vf.mIndices[3 * t + 0];
            const std::uint32_t i2 = vf.mIndices[3 * t + 1];
            const std::uint32_t i3 = vf.mIndices[3 * t + 2];
            if (i1 >= std::uint32_t(n) || i2 >= std::uint32_t(n) || i3 >= std::uint32_t(n))
            {
                continue;
            }

            const float* v1 = vf.mPositions[i1].getF32ptr();
            const float* v2 = vf.mPositions[i2].getF32ptr();
            const float* v3 = vf.mPositions[i3].getF32ptr();
            const LLVector2& w1 = vf.mTexCoords[i1];
            const LLVector2& w2 = vf.mTexCoords[i2];
            const LLVector2& w3 = vf.mTexCoords[i3];

            const float x1 = v2[0] - v1[0], x2 = v3[0] - v1[0];
            const float y1 = v2[1] - v1[1], y2 = v3[1] - v1[1];
            const float z1 = v2[2] - v1[2], z2 = v3[2] - v1[2];
            const float s1 = w2.mV[0] - w1.mV[0], s2 = w3.mV[0] - w1.mV[0];
            const float t1 = w2.mV[1] - w1.mV[1], t2 = w3.mV[1] - w1.mV[1];

            const float rd = s1 * t2 - s2 * t1;
            if (!std::isfinite(rd))
            {
                continue;
            }
            const float r = ((rd * rd) > 1.192092896e-07f) ? (1.0f / rd) : ((rd > 0.0f) ? 1024.f : -1024.f);
            const float sx = (t2 * x1 - t1 * x2) * r;
            const float sy = (t2 * y1 - t1 * y2) * r;
            const float sz = (t2 * z1 - t1 * z2) * r;
            const float tx = (s1 * x2 - s2 * x1) * r;
            const float ty = (s1 * y2 - s2 * y1) * r;
            const float tz = (s1 * z2 - s2 * z1) * r;
            if (!std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(sz) ||
                !std::isfinite(tx) || !std::isfinite(ty) || !std::isfinite(tz))
            {
                continue;
            }

            for (std::uint32_t idx : {i1, i2, i3})
            {
                tan1[idx * 3u + 0] += sx;
                tan1[idx * 3u + 1] += sy;
                tan1[idx * 3u + 2] += sz;
                tan2[idx * 3u + 0] += tx;
                tan2[idx * 3u + 1] += ty;
                tan2[idx * 3u + 2] += tz;
            }
        }

        for (S32 i = 0; i < n; ++i)
        {
            const float* np = vf.mNormals[i].getF32ptr();
            float nx = std::isfinite(np[0]) ? np[0] : 0.f;
            float ny = std::isfinite(np[1]) ? np[1] : 0.f;
            float nz = std::isfinite(np[2]) ? np[2] : 1.f;
            const float nLenSq = nx * nx + ny * ny + nz * nz;
            if (nLenSq > 1e-12f && std::isfinite(nLenSq))
            {
                const float invN = 1.0f / std::sqrt(nLenSq);
                nx *= invN; ny *= invN; nz *= invN;
            }
            else
            {
                nx = 0.f; ny = 0.f; nz = 1.f;
            }

            const float tx = tan1[std::size_t(i) * 3u + 0];
            const float ty = tan1[std::size_t(i) * 3u + 1];
            const float tz = tan1[std::size_t(i) * 3u + 2];
            const float ndott = nx * tx + ny * ty + nz * tz;
            float ox = tx - nx * ndott;
            float oy = ty - ny * ndott;
            float oz = tz - nz * ndott;
            const float oLenSq = ox * ox + oy * oy + oz * oz;
            if (oLenSq > 1e-7f && std::isfinite(oLenSq))
            {
                const float invO = 1.0f / std::sqrt(oLenSq);
                ox *= invO; oy *= invO; oz *= invO;
                const float cx = ny * tz - nz * ty;
                const float cy = nz * tx - nx * tz;
                const float cz = nx * ty - ny * tx;
                const float bx = tan2[std::size_t(i) * 3u + 0];
                const float by = tan2[std::size_t(i) * 3u + 1];
                const float bz = tan2[std::size_t(i) * 3u + 2];
                const float hand = (cx * bx + cy * by + cz * bz) < 0.f ? -1.f : 1.f;
                outTangents4[std::size_t(i) * 4u + 0] = ox;
                outTangents4[std::size_t(i) * 4u + 1] = oy;
                outTangents4[std::size_t(i) * 4u + 2] = oz;
                outTangents4[std::size_t(i) * 4u + 3] = hand;
            }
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
        std::unordered_map<const LLViewerRegion*, std::uint8_t> prevSlots = mRegionSlots;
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
        if (prevSlots != mRegionSlots)
        {
            for (auto& kv : mVolumes)
            {
                enqueueDirty(kv.second, kDirtyPlacement);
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

        std::array<S32, 32> stackIndices{};
        std::array<LLStochasticLayerRank::Box, 32> stackBoxes{};
        std::vector<S32> heapIndices;
        std::vector<LLStochasticLayerRank::Box> heapBoxes;
        std::size_t eligibleCount = 0;

        for (S32 f = 0; f < numFaces; ++f)
        {
            LLFace* facep = drawable->getFace(f);
            const LLTextureEntry* tep = vobj->getTE(f);
            const LLVolumeFace& vf = vol->getVolumeFace(f);
            if (facep && tep && vf.mExtents && faceEntersBlendedStochastic(vobj, facep, tep))
            {
                const float* lo = vf.mExtents[0].getF32ptr();
                const float* hi = vf.mExtents[1].getF32ptr();
                const LLStochasticLayerRank::Box box{{lo[0], lo[1], lo[2]}, {hi[0], hi[1], hi[2]}};
                if (numFaces <= 32)
                {
                    stackIndices[eligibleCount] = f;
                    stackBoxes[eligibleCount] = box;
                }
                else
                {
                    heapIndices.push_back(f);
                    heapBoxes.push_back(box);
                }
                ++eligibleCount;
            }
        }

        std::array<std::uint8_t, 32> stackRanks{};
        std::vector<std::uint8_t> heapRanks;
        if (numFaces > 32) heapRanks.assign(std::size_t(numFaces), 0);

        if (eligibleCount > 0)
        {
            if (numFaces <= 32)
            {
                LLStochasticLayerRank::assign(
                    eligibleCount,
                    [&](std::size_t idx) { return stackBoxes[idx]; },
                    [&](std::size_t idx, std::uint8_t r) { stackRanks[stackIndices[idx]] = r; });
            }
            else
            {
                LLStochasticLayerRank::assign(
                    eligibleCount,
                    [&](std::size_t idx) { return heapBoxes[idx]; },
                    [&](std::size_t idx, std::uint8_t r) { heapRanks[heapIndices[idx]] = r; });
            }
        }

        for (S32 f = 0; f < numFaces; ++f)
        {
            const std::uint8_t r = (numFaces <= 32) ? stackRanks[f] : heapRanks[f];
            if (entry.faces[f].stochasticRank != r)
            {
                entry.faces[f].stochasticRank = r;
                entry.dirtyBits |= kDirtyLook;
                ++mCounters.siblingRankUpdates;
            }
        }
    }

    bool updateVolumePlacement(llgeometry::gl46::GlMeshRuntime& rt,
                               VolumeEntry& entry,
                               std::uint8_t& outRegionSlot,
                               bool& outModelChanged) noexcept
    {
        outModelChanged = false;
        LLVOVolume* vobj = entry.volume;
        LLDrawable* drawable = vobj ? vobj->mDrawable.get() : nullptr;
        if (!vobj || !drawable) return false;

        const LLVector3 planarScale = vobj->isVolumeGlobal() ? LLVector3(1.f, 1.f, 1.f) : vobj->getScale();
        // Rigged actor volumes (attachments & animesh) transform via inlineSkinTransform in agent space;
        // they never read PlacementRecord.model or direction (only PlacementRecord.scale when planar).
        if (entry.cachedActor != nullptr && entry.exclusivelySkinned &&
            entry.placementSlot &&
            entry.hasPublishedModel &&
            entry.lastPublishedScale == planarScale &&
            (entry.dirtyBits & ~kDirtyPlacement) == 0)
        {
            outRegionSlot = 0;
            return true;
        }

        bool agentSpace = false;
        outRegionSlot = 0;
        const bool animatedChild = drawable->isState(LLDrawable::ANIMATED_CHILD);
        if (animatedChild)
        {
            // S6: Suppress reentrant notifyVolumeTransformChanged during temporary xform toggle!
            mProcessingPlacement = true;
            vobj->updateRelativeXform(true);
        }
        LLMatrix4 model = vobj->getRelativeXform();
        LLMatrix3 normalMat = vobj->getRelativeXformInvTrans();
        if (animatedChild)
        {
            vobj->updateRelativeXform(false);
            mProcessingPlacement = false;
        }

        const bool activeTransform = animatedChild || drawable->isActive();
        if (activeTransform)
        {
            agentSpace = true;
            model *= (animatedChild ? drawable->getWorldMatrix() : drawable->getRenderMatrix());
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

        const bool modelChanged = !entry.hasPublishedModel ||
                                  entry.lastAgentSpace != agentSpace ||
                                  entry.lastPublishedScale != planarScale ||
                                  entry.lastRegionSlot != outRegionSlot ||
                                  std::memcmp(entry.lastPublishedModel.mMatrix, model.mMatrix, sizeof(model.mMatrix)) != 0;

        // S6 fast-out: if placement row is already allocated and model/region/scale have not moved, do zero work!
        if (entry.placementSlot && !modelChanged)
        {
            return true;
        }

        // Active attachments include the parent transform. Only recompute
        // this basis when publishing a changed placement. Translation has
        // no effect on a normal, so the linear part is sufficient.
        if (activeTransform)
        {
            const glm::mat3 linear(glm::make_mat4(&model.mMatrix[0][0]));
            const F32 det = glm::determinant(linear);
            if (std::isfinite(det) && std::abs(det) >= std::numeric_limits<F32>::min())
            {
                const glm::mat3 normal = glm::transpose(glm::inverse(linear));
                for (int c = 0; c < 3; ++c)
                {
                    for (int r = 0; r < 3; ++r)
                        normalMat.mMatrix[c][r] = normal[c][r];
                }
            }
        }

        // H18: Invalidate BOTH old and new world AABBs in LLShadowDirtyFeed ONLY when a fixed static caster moves
        // (never for rigged avatar attachments, animesh, flexi, spinning objects, or active movers!).
        if (entry.cachedActor == nullptr)
        {
            llprojectorpool::Aabb curAabb{};
            const bool hasCurAabb = LLShadowDirtyFeed::extentsOf(drawable, curAabb);
            if (modelChanged)
            {
                if (entry.hasLastAabb)
                {
                    LLShadowDirtyFeed::pushBoxForDrawable(drawable, entry.lastAabb, LLShadowDirtyFeed::Cause::Mover);
                }
                if (hasCurAabb)
                {
                    if (LLShadowDirtyFeed::pushBoxForDrawable(drawable, curAabb, LLShadowDirtyFeed::Cause::Mover))
                    {
                        entry.lastAabb = curAabb;
                        entry.hasLastAabb = true;
                    }
                    else
                    {
                        entry.hasLastAabb = false;
                    }
                }
            }
            else if (hasCurAabb && !entry.hasLastAabb)
            {
                entry.lastAabb = curAabb;
                entry.hasLastAabb = true;
            }
        }
        else
        {
            entry.hasLastAabb = false;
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

        std::uint32_t flags = kPlacementValid;
        if (agentSpace) flags |= kPlacementAgentSpace;
        if (drawable->isActive()) flags |= kPlacementActive;

        std::uint32_t movedDisplay = 0;
        if (entry.hasPublishedModel && modelChanged && entry.lastAgentSpace == agentSpace)
        {
            for (int c = 0; c < 4; ++c)
            {
                rec.previous[c] = {
                    entry.lastPublishedModel.mMatrix[c][0],
                    entry.lastPublishedModel.mMatrix[c][1],
                    entry.lastPublishedModel.mMatrix[c][2],
                    entry.lastPublishedModel.mMatrix[c][3]};
            }
            movedDisplay = rt.displaySerial();
            flags |= kPlacementHasHistory;
        }
        else
        {
            for (int c = 0; c < 4; ++c)
            {
                rec.previous[c] = rec.model[c];
            }
        }

        rec.scale = {planarScale.mV[0], planarScale.mV[1], planarScale.mV[2], 1.f};
        rec.meta = {movedDisplay, entry.continuityEpoch, entry.objectSerial, flags};

        if (!entry.placementSlot)
        {
            auto slot = rt.placements().acquire(rec);
            if (!slot)
            {
                LL_WARNS_ONCE("MeshStore") << "Placement slab allocation denied under MemoryLedger budget" << LL_ENDL;
                ++mCounters.sliceDenials;
                return false;
            }
            entry.placementSlot = *slot;
        }
        else
        {
            rt.placements().update(entry.placementSlot, rec);
        }

        entry.lastPublishedModel = model;
        entry.lastPublishedScale = planarScale;
        entry.lastAgentSpace = agentSpace;
        entry.lastRegionSlot = outRegionSlot;
        entry.hasPublishedModel = true;
        outModelChanged = modelChanged;
        return true;
    }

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
        std::vector<float> localTangents4;
        if (!vf.mTangents)
        {
            computeSafeLocalTangents(vf, localTangents4);
        }

        for (S32 i = 0; i < n; ++i)
        {
            LLVector2 baseTc = vf.mTexCoords ? vf.mTexCoords[i] : LLVector2(0.f, 0.f);
            if (!std::isfinite(baseTc.mV[0]) || !std::isfinite(baseTc.mV[1]))
            {
                baseTc.set(0.f, 0.f);
            }
            const LLVector4a safeNormal = meshSourceNormal(vf, i);
            if (doPlanar)
            {
                const float* p = vf.mPositions[i].getF32ptr();
                const float* nm = safeNormal.getF32ptr();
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

            LLVector4a srcTan(0.f, 0.f, 1.f, 1.f);
            if (vf.mTangents)
            {
                const float* rt = vf.mTangents[i].getF32ptr();
                if (std::isfinite(rt[0]) && std::isfinite(rt[1]) && std::isfinite(rt[2]) && std::isfinite(rt[3]))
                {
                    srcTan.set(rt[0], rt[1], rt[2], rt[3]);
                }
            }
            else
            {
                const float* lt = &localTangents4[std::size_t(i) * 4u];
                srcTan.set(lt[0], lt[1], lt[2], lt[3]);
            }
            LLVector4a binorm;
            binorm.setCross3(safeNormal, srcTan);
            binorm.mul(srcTan.getF32ptr()[3]);

            LLMatrix4a tangentToObj;
            tangentToObj.setRows(srcTan, binorm, safeNormal);

            LLVector4a t0, tangWorld;
            tangentToObj.rotate(LLVector4a(cosAng, sinAng, 0.f), t0);
            matNormal.rotate(t0, tangWorld);
            if (isActive)
            {
                LLVector3 tv(tangWorld.getF32ptr());
                tv *= bumpQuat;
                tangWorld.load3(tv.mV);
            }
            tangWorld.normalize3fast_checked();

            LLVector4a t1, binormWorld;
            tangentToObj.rotate(binormalDir, t1);
            matNormal.rotate(t1, binormWorld);
            if (isActive)
            {
                LLVector3 bv(binormWorld.getF32ptr());
                bv *= bumpQuat;
                binormWorld.load3(bv.mV);
            }
            binormWorld.normalize3fast_checked();

            const float u1 = baseTc.mV[0] + bumpSLight.dot3(tangWorld).getF32();
            const float v1 = baseTc.mV[1] + bumpTLight.dot3(binormWorld).getF32();
            outUvPairs[std::size_t(i) * 2u + 0] = std::isfinite(u1) ? u1 : baseTc.mV[0];
            outUvPairs[std::size_t(i) * 2u + 1] = std::isfinite(v1) ? v1 : baseTc.mV[1];
        }
        (void)faceIdx;
    }

    // Field-wise padding-free content key including decoded (mNumVertices, mNumIndices) (Codex (b), S2, F7).
    Key buildMeshKey(const LLVOVolume* vobj,
                     S32 faceIdx,
                     const LLVolumeFace& vf,
                     bool rigged,
                     const LLMeshSkinInfo* skin) const noexcept
    {
        Key key{};
        const LLVolume* vol = vobj->getVolume();
        key.lod = static_cast<Index>(std::max<S32>(0, vobj->getLOD()));
        key.face = static_cast<Index>(faceIdx);

        if (vobj->isMesh())
        {
            Hasher128 h(0x4d455348ull);
            h.addBytes(vol->getParams().getSculptID().mData, 16);
            h.addScalar(std::int32_t(vf.mNumVertices));
            h.addScalar(std::int32_t(vf.mNumIndices));
            key.asset = h.finish();
        }
        else if (vobj->isSculpted())
        {
            Hasher128 h(0x5c0197ull);
            h.addBytes(vol->getParams().getSculptID().mData, 16);
            h.addScalar(vol->getParams().getSculptType());
            h.addScalar(std::int32_t(vol->getSculptLevel()));
            h.addScalar(std::int32_t(vf.mNumVertices));
            h.addScalar(std::int32_t(vf.mNumIndices));
            key.asset = h.finish();
        }
        else
        {
            const LLVolumeParams& vp = vol->getParams();
            Hasher128 h(0x921d54a9eull);
            h.addFloat(vol->getDetail());
            h.addScalar(vp.getPathParams().getCurveType());
            h.addScalar(vp.getProfileParams().getCurveType());
            h.addFloat(vp.getProfileParams().getBegin());
            h.addFloat(vp.getProfileParams().getEnd());
            h.addFloat(vp.getProfileParams().getHollow());
            h.addFloat(vp.getPathParams().getBegin());
            h.addFloat(vp.getPathParams().getEnd());
            h.addFloat(vp.getPathParams().getScaleX());
            h.addFloat(vp.getPathParams().getScaleY());
            h.addFloat(vp.getPathParams().getShearX());
            h.addFloat(vp.getPathParams().getShearY());
            h.addFloat(vp.getPathParams().getTwistBegin());
            h.addFloat(vp.getPathParams().getTwist());
            h.addFloat(vp.getPathParams().getRadiusOffset());
            h.addFloat(vp.getPathParams().getTaperX());
            h.addFloat(vp.getPathParams().getTaperY());
            h.addFloat(vp.getPathParams().getRevolutions());
            h.addFloat(vp.getPathParams().getSkew());
            h.addScalar(std::int32_t(vf.mNumVertices));
            h.addScalar(std::int32_t(vf.mNumIndices));
            key.asset = h.finish();
        }

        if (rigged && skin)
        {
            Hasher128 hb(0xb14d54a9eull);
            // The final legal weight ordinal depends on the admitted palette.
            hb.addScalar(static_cast<std::uint32_t>(skin->mJointNames.size()));
            const float* m = skin->mBindShapeMatrix.getF32ptr();
            for (int i = 0; i < 16; ++i)
            {
                hb.addFloat(m[i]);
            }
            key.bindShape = hb.finish();
        }
        return key;
    }

    bool ensureFaceMeshSlice(llgeometry::gl46::GlMeshRuntime& rt,
                             VolumeEntry& entry,
                             S32 faceIdx,
                             LLFace* facep,
                             bool& outPermanentGeometryRejection) noexcept
    {
        outPermanentGeometryRejection = false;
        LLVOVolume* vobj = entry.volume;
        LLVolume* vol = vobj ? vobj->getVolume() : nullptr;
        if (!vobj || !vol || faceIdx >= vol->getNumVolumeFaces()) return false;

        FaceEntry& fe = entry.faces[faceIdx];
        const LLVolumeFace& vf = vol->getVolumeFace(faceIdx);
        if (vf.mNumVertices <= 0 || vf.mNumAllocatedVertices < vf.mNumVertices ||
            vf.mNumIndices < 3 || (vf.mNumIndices % 3) != 0 ||
            !vf.mPositions || !vf.mNormals || !vf.mIndices)
        {
            return false;
        }
        if (vf.mNumVertices > 65536)
        {
            outPermanentGeometryRejection = true;
            return false;
        }

        const bool rigged = faceIsRiggedNow(vobj, facep);
        const LLMeshSkinInfo* skin = rigged ? facep->mSkinInfo.get() : nullptr;
        if (rigged && (!skin || !vf.mWeights))
        {
            return false;
        }
        if (skin && (skin->mJointNames.empty() || skin->mJointNames.size() > LL_MAX_JOINTS_PER_MESH_OBJECT ||
                     skin->mInvBindMatrix.size() < skin->mJointNames.size() ||
                     skin->mJointNums.size() < skin->mJointNames.size()))
        {
            ++mCounters.pose.emptyJoints;
            outPermanentGeometryRejection = skin->mJointNames.size() > LL_MAX_JOINTS_PER_MESH_OBJECT;
            return false;
        }

        const LLTextureEntry* tep = vobj->getTE(faceIdx);
        const bool needOriginal = rigged && tep && (tep->getTexGen() == LLTextureEntry::TEX_GEN_PLANAR);
        const Key key = buildMeshKey(vobj, faceIdx, vf, rigged, skin);
        const Schema wantSchema{2u, rigged, needOriginal, false};

        const Index vertices = static_cast<Index>(vf.mNumVertices);
        const Index indices = static_cast<Index>(vf.mNumIndices);
        auto& pending = entry.candidates[faceIdx];
        if (pending.slice.handle && (pending.key != key || pending.slice.schema != wantSchema))
        {
            rt.store().remove(pending.slice.handle, llgeometry::nextFenceSerial());
            pending = {};
        }
        if (pending.slice.handle ||
            (fe.meshHandle && fe.meshKey == key && fe.meshSchema == wantSchema &&
             rt.store().contains(fe.meshHandle)))
        {
            return true;
        }

        // Repeated chairs take a reference without packing the same mesh
        // or spending another upload. Only misses consume display capacity.
        if (auto hit = rt.store().acquireResident(key, wantSchema, kCanonicalSliceRevision, vertices, indices))
        {
            pending = {key, *hit};
            return true;
        }
        Slice request{};
        request.vertices = vertices;
        request.indices = indices;
        request.schema = wantSchema;
        if (!mBudget.admits(request.bytes()))
        {
            ++mCounters.deferredSliceUploads;
            return false;
        }

        // Validate EVERY triangle index up front before touching tangents or vertex buffers!
        const S32 n = vf.mNumVertices;
        for (S32 k = 0; k < vf.mNumIndices; ++k)
        {
            if (vf.mIndices[k] >= std::uint32_t(n))
            {
                outPermanentGeometryRejection = true;
                return false;
            }
        }

        std::vector<float> localTangents4;
        if (!vf.mTangents)
        {
            computeSafeLocalTangents(vf, localTangents4);
        }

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
                const float* rawPos = vf.mPositions[i].getF32ptr();
                if (!std::isfinite(rawPos[0]) || !std::isfinite(rawPos[1]) || !std::isfinite(rawPos[2]))
                {
                    outPermanentGeometryRejection = true;
                    return false;
                }
                const LLVector4a safeSrcNorm = meshSourceNormal(vf, i);
                const float* rawTan = vf.mTangents ? vf.mTangents[i].getF32ptr() : &localTangents4[std::size_t(i) * 4u];
                const bool tanOk = std::isfinite(rawTan[0]) && std::isfinite(rawTan[1]) &&
                                   std::isfinite(rawTan[2]) && std::isfinite(rawTan[3]);
                const LLVector4a safeSrcTan(
                    tanOk ? rawTan[0] : 0.f,
                    tanOk ? rawTan[1] : 0.f,
                    tanOk ? rawTan[2] : 1.f,
                    tanOk ? rawTan[3] : 1.f);

                LLVector4a pOut, nOut, tOut;
                bindVert.affineTransform(vf.mPositions[i], pOut);
                bindNorm.rotate(safeSrcNorm, nOut);
                bindNorm.rotate(safeSrcTan, tOut);

                const float* pp = pOut.getF32ptr();
                if (!std::isfinite(pp[0]) || !std::isfinite(pp[1]) || !std::isfinite(pp[2]))
                {
                    outPermanentGeometryRejection = true;
                    return false;
                }
                const float* nn = nOut.getF32ptr();
                const float* tt = tOut.getF32ptr();
                const float* ww = vf.mWeights[i].getF32ptr();
                const float u0 = (vf.mTexCoords && std::isfinite(vf.mTexCoords[i].mV[0])) ? vf.mTexCoords[i].mV[0] : 0.0f;
                const float v0 = (vf.mTexCoords && std::isfinite(vf.mTexCoords[i].mV[1])) ? vf.mTexCoords[i].mV[1] : 0.0f;

                positions[4 * i + 0] = pp[0];
                positions[4 * i + 1] = pp[1];
                positions[4 * i + 2] = pp[2];
                positions[4 * i + 3] = 1.0f;

                const bool nOutOk = std::isfinite(nn[0]) && std::isfinite(nn[1]) && std::isfinite(nn[2]);
                const bool tOutOk = std::isfinite(tt[0]) && std::isfinite(tt[1]) && std::isfinite(tt[2]);
                shading[12 * i + 0] = nOutOk ? nn[0] : 0.0f;
                shading[12 * i + 1] = nOutOk ? nn[1] : 0.0f;
                shading[12 * i + 2] = nOutOk ? nn[2] : 1.0f;
                shading[12 * i + 3] = 0.0f;
                shading[12 * i + 4] = tOutOk ? tt[0] : 0.0f;
                shading[12 * i + 5] = tOutOk ? tt[1] : 0.0f;
                shading[12 * i + 6] = tOutOk ? tt[2] : 1.0f;
                shading[12 * i + 7] = safeSrcTan.getF32ptr()[3];
                shading[12 * i + 8] = u0;
                shading[12 * i + 9] = v0;
                shading[12 * i + 10] = 0.0f;
                shading[12 * i + 11] = 0.0f;

                float fracSum = 0.f;
                for (int c = 0; c < 4; ++c)
                {
                    float wv{};
                    if (!remapWeight(ww[c], skin->mJointNames.size(), LL_MAX_JOINTS_PER_MESH_OBJECT, wv))
                    {
                        outPermanentGeometryRejection = true;
                        return false;
                    }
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
                    const float* on = safeSrcNorm.getF32ptr();
                    original[8 * i + 0] = rawPos[0];
                    original[8 * i + 1] = rawPos[1];
                    original[8 * i + 2] = rawPos[2];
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
                if (!std::isfinite(pp[0]) || !std::isfinite(pp[1]) || !std::isfinite(pp[2]))
                {
                    outPermanentGeometryRejection = true;
                    return false;
                }
                const LLVector4a safeNormal = meshSourceNormal(vf, i);
                const float* nn = safeNormal.getF32ptr();
                const float* tt = vf.mTangents ? vf.mTangents[i].getF32ptr() : &localTangents4[std::size_t(i) * 4u];
                const bool tOk = std::isfinite(tt[0]) && std::isfinite(tt[1]) &&
                                 std::isfinite(tt[2]) && std::isfinite(tt[3]);
                const float u0 = (vf.mTexCoords && std::isfinite(vf.mTexCoords[i].mV[0])) ? vf.mTexCoords[i].mV[0] : 0.0f;
                const float v0 = (vf.mTexCoords && std::isfinite(vf.mTexCoords[i].mV[1])) ? vf.mTexCoords[i].mV[1] : 0.0f;

                positions[4 * i + 0] = pp[0];
                positions[4 * i + 1] = pp[1];
                positions[4 * i + 2] = pp[2];
                positions[4 * i + 3] = 1.0f;

                shading[12 * i + 0] = nn[0];
                shading[12 * i + 1] = nn[1];
                shading[12 * i + 2] = nn[2];
                shading[12 * i + 3] = 0.0f;
                shading[12 * i + 4] = tOk ? tt[0] : 0.0f;
                shading[12 * i + 5] = tOk ? tt[1] : 0.0f;
                shading[12 * i + 6] = tOk ? tt[2] : 1.0f;
                shading[12 * i + 7] = tOk ? tt[3] : 1.0f;
                shading[12 * i + 8] = u0;
                shading[12 * i + 9] = v0;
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
            // S2 & S7: Constant canonical revision 1 (no per-volume revision collision/throws),
            // staged via mSliceUploadRing -> glCopyNamedBufferSubData.
            published = rt.store().put(
                key,
                kCanonicalSliceRevision,
                src,
                [&](const Slice& s, const PageBuffers& gpu)
                {
                    llgeometry::gl46::uploadMeshSliceToGl(s, gpu, src, &rt.sliceUploadRing());
                });
        }
        catch (...)
        {
            published.reset();
        }
        if (!published)
        {
            ++mCounters.sliceDenials;
            LL_WARNS_ONCE("MeshStore") << "MeshStore slice publication denied or invalid; retaining fallback buffer" << LL_ENDL;
            // An older handle can keep the previous unit visible, but cannot
            // satisfy this edit. Leave the dirty bits set for the retry.
            return false;
        }

        if (rt.store().stats().uploads > prevUploads)
        {
            mBudget.charge(published->bytes());
        }
        pending = {key, *published};
        return true;
    }

    static void releaseCandidates(llgeometry::gl46::GlMeshRuntime& rt, VolumeEntry& entry)
    {
        for (const auto& pending : entry.candidates)
        {
            if (pending.slice.handle)
                rt.store().remove(pending.slice.handle, llgeometry::nextFenceSerial());
        }
        entry.candidates.clear();
    }

    bool stageFaceLookAndPendingBinding(llgeometry::gl46::GlMeshRuntime& rt,
                                        VolumeEntry& entry,
                                        S32 faceIdx,
                                        LLFace* facep,
                                        std::uint8_t regionSlot,
                                        const LLVector3& primaryLightRay,
                                        LookDraft& draft) noexcept
    {
        LLVOVolume* vobj = entry.volume;
        const LLVolume* vol = vobj ? vobj->getVolume() : nullptr;
        const LLTextureEntry* tep = vobj ? vobj->getTE(faceIdx) : nullptr;
        if (!vobj || !vol || !facep || !tep || faceIdx >= vol->getNumVolumeFaces()) return false;

        FaceEntry& fe = draft.face;
        const LLVolumeFace& vf = vol->getVolumeFace(faceIdx);
        const bool rigged = faceIsRiggedNow(vobj, facep);
        const auto* gltfMat = static_cast<const LLFetchedGLTFMaterial*>(tep->getGLTFRenderMaterial());
        const LLMaterial* legacyMat = gltfMat ? nullptr : tep->getMaterialParams().get();
        if (legacyMat && legacyMat->isEmpty()) legacyMat = nullptr;

        const bool classicBump = !gltfMat && !legacyMat && (tep->getBumpmap() != 0);
        fe.hasClassicBump = classicBump;
        if (!classicBump) fe.privateUv.reset();

        LookRecord& look = draft.row;
        std::uint32_t flags = 0;
        if (rigged) flags |= kLookRigged;
        if (tep->getTexGen() == LLTextureEntry::TEX_GEN_PLANAR) flags |= kLookPlanar;
        if (tep->getFullbright()) flags |= kLookFullbright;
        if (facep->hasMedia()) flags |= kLookHasMedia;

        if (facep->isState(LLFace::TEXTURE_ANIM) && facep->mTextureMatrix && !gltfMat)
        {
            flags |= kLookTexAnim;
            const auto& tm = *facep->mTextureMatrix;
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

                if (!fe.privateUv || !fe.bumpSig.equals(sig) || (entry.dirtyBits & kDirtyMesh) != 0)
                {
                    std::vector<float> uvPairs;
                    computeLegacyBumpUv1(vobj, facep, faceIdx, vf, rigged, primaryLightRay, uvPairs);
                    auto alloc = rt.privateUvs().publish(uvPairs);
                    if (!alloc) return false;
                    fe.privateUv = *alloc;
                    fe.bumpSig = sig;
                }
            }

            const bool hasPrivUv = classicBump && fe.privateUv.has_value();
            if (hasPrivUv) flags |= kLookPrivateBumpUV;
            look.cosineMask = {c0, c1, c2, static_cast<float>(chMask)};
            look.sineBump = {sn0, sn1, sn2, hasPrivUv ? 1.0f : 0.0f};
        }

        LLColor4U tintColor;
        if (gltfMat)
        {
            tintColor = LLColor4U(LLColor4(gltfMat->mBaseColor));
        }
        else
        {
            tintColor = LLColor4U(tep->getColor());
            const bool inAlphaPool = facep->isInAlphaPool();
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
            if (!slot)
            {
                LL_WARNS_ONCE("MeshStore") << "Look slab allocation denied under MemoryLedger budget" << LL_ENDL;
                ++mCounters.sliceDenials;
                return false;
            }
            fe.lookSlot = *slot;
            ++fe.lookRevision;
        }
        fe.lookReady = true;

        // S3: Stage binding in fe.pendingBinding; only publish onto LLFace once GPU slab rows confirm flush!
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
        fe.pendingBinding = binding;
        return true;
    }

    void teardownVolumeBindingsAndEnsureFallback(VolumeEntry& entry,
                                                 LLDrawable* drawable,
                                                 bool allowRebuild = true) noexcept
    {
        setEntryReadyState(entry, false);
        if (!drawable || drawable->isDead())
        {
            return;
        }
        bool retiredVboPresent = false;
        const S32 nf = drawable->getNumFaces();
        for (S32 f = 0; f < nf; ++f)
        {
            if (LLFace* facep = drawable->getFace(f))
            {
                if (facep->meshBinding().valid && facep->getVertexBuffer() == nullptr)
                {
                    retiredVboPresent = true;
                }
                facep->clearMeshBinding();
                for (auto* di = facep->mDrawInfo; di; di = di->mNextFacePass)
                {
                    di->mMeshBinding.valid = false;
                }
            }
        }
        if (allowRebuild && retiredVboPresent &&
            gPipeline.isInit() && !LLApp::isExiting() &&
            entry.volume && !entry.volume->isDead() && !entry.volume->isNoLOD())
        {
            gPipeline.markRebuild(drawable, LLDrawable::REBUILD_VOLUME);
        }
    }

    bool canRetainPreviousPublishedBindings(const llgeometry::gl46::GlMeshRuntime& rt,
                                            const VolumeEntry& entry,
                                            LLDrawable* drawable,
                                            S32 numFaces) const noexcept
    {
        if (!entry.ready || !drawable || numFaces <= 0 || S32(entry.faces.size()) != numFaces)
        {
            return false;
        }
        if (!entry.placementSlot)
        {
            return false;
        }
        for (S32 f = 0; f < numFaces; ++f)
        {
            const LLFace* facep = drawable->getFace(f);
            const FaceEntry& fe = entry.faces[f];
            if (!facep || !facep->meshBinding().valid ||
                !fe.meshHandle || facep->meshBinding().slice.handle != fe.meshHandle ||
                !rt.store().contains(fe.meshHandle) ||
                !fe.lookSlot || !rt.looks().isPublished(fe.lookSlot))
            {
                return false;
            }
        }
        return true;
    }

    void releaseVolumeGpuResources(llgeometry::gl46::GlMeshRuntime* rt,
                                   VolumeEntry& entry,
                                   bool allowRebuild = true) noexcept
    {
        mResidentTransitions.erase(entry.volume);
        detachGltfSubscriptions(entry);
        teardownVolumeBindingsAndEnsureFallback(
            entry, entry.volume ? entry.volume->mDrawable.get() : nullptr, allowRebuild);
        syncActorAssociation(entry, nullptr);
        if (entry.hasLastAabb)
        {
            LLShadowDirtyFeed::pushBox(entry.lastAabb, LLShadowDirtyFeed::Cause::Edit);
            entry.hasLastAabb = false;
        }
        if (!rt) return;
        releaseCandidates(*rt, entry);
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
            if (fe.meshHandle)
            {
                rt->store().remove(fe.meshHandle, fence);
                fe.meshHandle = {};
            }
        }
    }

    enum class VolumeProcessOutcome : std::uint8_t
    {
        Erased,
        UnchangedReady,
        StagedForCommit,
        DeferredNextDisplay,
        PermanentFallback,
    };

    VolumeProcessOutcome stageOneVolume(llgeometry::gl46::GlMeshRuntime& rt,
                                        LLVOVolume* vobj,
                                        const LLVector3& bumpLightRay,
                                        std::uint32_t curDisplay) noexcept
    {
        auto it = mVolumes.find(vobj);
        if (it == mVolumes.end()) return VolumeProcessOutcome::Erased;
        VolumeEntry& entry = it->second;

        if (!eligibleVolume(vobj))
        {
            releaseVolumeGpuResources(&rt, entry);
            mVolumes.erase(it);
            return VolumeProcessOutcome::Erased;
        }

        syncActorAssociation(entry, resolveVolumeActor(vobj));

        LLDrawable* drawable = vobj->mDrawable.get();
        const LLVolume* vol = vobj->getVolume();
        if (!drawable || !vol || vobj->isNoLOD() ||
            (vobj->isMesh() && (!vol->isMeshAssetLoaded() || (!vobj->getSkinInfo() && !vobj->isSkinInfoUnavaliable()))))
        {
            teardownVolumeBindingsAndEnsureFallback(entry, drawable);
            entry.lastFailedDisplay = curDisplay;
            return VolumeProcessOutcome::DeferredNextDisplay;
        }

        const S32 lod = vobj->getLOD();
        const S32 sculptLvl = vol->getSculptLevel();
        if (entry.lastLod != lod || entry.lastSculptLevel != sculptLvl)
        {
            entry.lastLod = lod;
            entry.lastSculptLevel = sculptLvl;
            entry.permanentGeometryFallback = false;
            entry.dirtyBits |= (kDirtyMesh | kDirtyLook);
        }
        if (entry.permanentGeometryFallback)
        {
            return VolumeProcessOutcome::PermanentFallback;
        }

        const S32 numFaces = std::min<S32>(drawable->getNumFaces(), vol->getNumVolumeFaces());
        if (numFaces <= 0)
        {
            teardownVolumeBindingsAndEnsureFallback(entry, drawable);
            entry.lastFailedDisplay = curDisplay;
            return VolumeProcessOutcome::DeferredNextDisplay;
        }

        if (S32(entry.faces.size()) != numFaces)
        {
            releaseCandidates(rt, entry);
            const Serial fence = llgeometry::nextFenceSerial();
            for (std::size_t k = std::size_t(numFaces); k < entry.faces.size(); ++k)
            {
                if (entry.faces[k].lookSlot) rt.looks().release(entry.faces[k].lookSlot, fence);
                if (entry.faces[k].privateUv) rt.privateUvs().retire(*entry.faces[k].privateUv, fence);
                if (entry.faces[k].meshHandle) rt.store().remove(entry.faces[k].meshHandle, fence);
            }
            entry.faces.resize(std::size_t(numFaces));
            entry.dirtyBits |= (kDirtyMesh | kDirtyLook);
        }

        const std::uint32_t priorDirtyBits = entry.dirtyBits;
        const bool placementOnly = entry.ready && (priorDirtyBits & ~kDirtyPlacement) == 0 &&
            (!drawable->isActive() || std::none_of(entry.faces.begin(), entry.faces.end(),
                [](const FaceEntry& f) { return f.hasClassicBump; }));

        std::uint8_t regionSlot = 0;
        bool modelChanged = false;
        if (!updateVolumePlacement(rt, entry, regionSlot, modelChanged))
        {
            if (!canRetainPreviousPublishedBindings(rt, entry, drawable, numFaces))
            {
                teardownVolumeBindingsAndEnsureFallback(entry, drawable);
            }
            entry.lastFailedDisplay = curDisplay;
            return VolumeProcessOutcome::DeferredNextDisplay;
        }

        // S6 fast-path: stationary or pure-transform update on an already-ready volume skips
        // GLTF subscription maps, sibling rank allocations, mesh baking, and non-bump Look rebuilds!
        if (placementOnly)
        {
            if (!modelChanged)
            {
                entry.dirtyBits = kDirtyNone;
                entry.isNewlyCreated = false;
                return VolumeProcessOutcome::UnchangedReady;
            }
            bool ok = true;
            for (S32 f = 0; f < numFaces; ++f)
            {
                LLFace* facep = drawable->getFace(f);
                if (!facep) { ok = false; break; }
                FaceEntry& fe = entry.faces[f];
                fe.pendingBinding.continuityEpoch = entry.continuityEpoch;
                fe.pendingBinding.regionSlot = faceIsRiggedNow(vobj, facep) ? 0u : regionSlot;
            }
            if (ok)
            {
                entry.stagedComplete = true;
                entry.isNewlyCreated = false;
                entry.dirtyBits = kDirtyNone;
                return VolumeProcessOutcome::StagedForCommit;
            }
        }

        if ((entry.dirtyBits & (kDirtyMaterial | kDirtyLook | kDirtyMesh)) != 0 || entry.isNewlyCreated)
        {
            refreshGltfSubscriptions(entry);
            recomputeObjectStochasticRanks(entry);
        }

        // Keep a partially admitted edit across displays. Do not retire a
        // resident mesh, change an existing look or release a bump stream
        // until every face has its requested mesh and all rows are reserved.
        const bool needMesh = !entry.ready || !entry.candidates.empty() ||
            (entry.dirtyBits & (kDirtyMesh | kDirtyLook | kDirtyMaterial)) != 0;
        if (needMesh) entry.candidates.resize(entry.faces.size());
        bool anyPermanentRejection = false;
        bool complete = true;
        for (S32 f = 0; f < numFaces; ++f)
        {
            LLFace* facep = drawable->getFace(f);
            if (!facep || (needMesh && !ensureFaceMeshSlice(rt, entry, f, facep, anyPermanentRejection)))
            {
                complete = false;
                break;
            }
        }

        entry.isNewlyCreated = false;
        if (complete)
        {
            std::vector<LookDraft> drafts(entry.faces.size());
            const Serial fence = llgeometry::nextFenceSerial();
            auto releaseUv = [&](const FaceEntry& discard, const FaceEntry& keep)
            {
                if (discard.privateUv && (!keep.privateUv ||
                    discard.privateUv->generation != keep.privateUv->generation))
                    rt.privateUvs().retire(*discard.privateUv, fence);
            };
            for (S32 f = 0; f < numFaces; ++f)
            {
                auto& draft = drafts[f];
                draft.face = entry.faces[f];
                if (needMesh && entry.candidates[f].slice.handle)
                {
                    const auto& pending = entry.candidates[f];
                    draft.face.meshHandle = pending.slice.handle;
                    draft.face.meshKey = pending.key;
                    draft.face.meshSchema = pending.slice.schema;
                    draft.face.slice = pending.slice;
                }
                if (!stageFaceLookAndPendingBinding(rt, entry, f, drawable->getFace(f),
                                                   regionSlot, bumpLightRay, draft))
                {
                    for (S32 j = 0; j <= f; ++j)
                    {
                        const auto& discard = drafts[j].face;
                        const auto& keep = entry.faces[j];
                        releaseUv(discard, keep);
                        if (discard.lookSlot && discard.lookSlot != keep.lookSlot)
                            rt.looks().release(discard.lookSlot, fence);
                    }
                    complete = false;
                    break;
                }
            }
            if (complete)
            {
                for (S32 f = 0; f < numFaces; ++f)
                {
                    auto& current = entry.faces[f];
                    auto& next = drafts[f].face;
                    if (current.lookSlot && rt.looks().update(current.lookSlot, drafts[f].row))
                        next.pendingBinding.lookRevision = ++next.lookRevision;
                    releaseUv(current, next);
                    if (current.meshHandle && current.meshHandle != next.meshHandle)
                        rt.store().remove(current.meshHandle, fence);
                    current = next;
                }
                entry.exclusivelySkinned = std::all_of(entry.faces.begin(), entry.faces.end(),
                    [](const FaceEntry& face) { return face.meshSchema.weighted; });
                if (entry.cachedActor) mDirtyActors.insert(entry.cachedActor);
                entry.candidates.clear(); // reference ownership transferred to faces
                entry.stagedComplete = true;
                entry.dirtyBits = kDirtyNone;
                return VolumeProcessOutcome::StagedForCommit;
            }
        }

        entry.stagedComplete = false;
        entry.lastFailedDisplay = curDisplay;
        if (anyPermanentRejection)
        {
            releaseCandidates(rt, entry);
            teardownVolumeBindingsAndEnsureFallback(entry, drawable);
            entry.permanentGeometryFallback = true;
            entry.dirtyBits = kDirtyNone;
            return VolumeProcessOutcome::PermanentFallback;
        }
        if (!canRetainPreviousPublishedBindings(rt, entry, drawable, numFaces))
        {
            teardownVolumeBindingsAndEnsureFallback(entry, drawable);
        }
        return VolumeProcessOutcome::DeferredNextDisplay;
    }

    // S3: Flush staged rows to GPU slabs FIRST, then verify isPublished() before setting FaceBinding.valid!
    void flushAndCommitStagedVolumes(llgeometry::gl46::GlMeshRuntime& rt,
                                     std::span<LLVOVolume* const> stagedVolumes,
                                     std::uint32_t curDisplay) noexcept
    {
        const bool flushOk = rt.flushTablesBeforeFirstView(/*allowCurrentReserve=*/true);
        if (!flushOk)
        {
            ++mCounters.flushFailures;
            LL_WARNS_ONCE("MeshStore") << "Area 5 slab flush incomplete; keeping unpublished faces on legacy buffers" << LL_ENDL;
        }

        for (LLVOVolume* vobj : stagedVolumes)
        {
            auto it = mVolumes.find(vobj);
            if (it == mVolumes.end()) continue;
            VolumeEntry& entry = it->second;
            LLDrawable* drawable = vobj ? vobj->mDrawable.get() : nullptr;
            if (!drawable || !entry.stagedComplete)
            {
                continue;
            }

            const S32 numFaces = std::min<S32>(drawable->getNumFaces(), S32(entry.faces.size()));
            bool rowsPublished = rt.placements().isPublished(entry.placementSlot);
            if (rowsPublished)
            {
                for (S32 f = 0; f < numFaces; ++f)
                {
                    if (!rt.looks().isPublished(entry.faces[f].lookSlot))
                    {
                        rowsPublished = false;
                        break;
                    }
                }
            }

            if (rowsPublished)
            {
                bool needsHandoff = !entry.ready;
                for (S32 f = 0; f < numFaces; ++f)
                {
                    if (LLFace* facep = drawable->getFace(f))
                    {
                        const auto& old = facep->meshBinding();
                        needsHandoff |= !old.valid ||
                            old.slice.schema.weighted != entry.faces[f].pendingBinding.slice.schema.weighted;
                        facep->setMeshBinding(entry.faces[f].pendingBinding);
                        for (auto* di = facep->mDrawInfo; di; di = di->mNextFacePass)
                        {
                            // A legacy batch can cover several faces. Only
                            // refresh draws created with a single mesh slice.
                            if (di->mMeshBinding.valid)
                            {
                                di->mMeshBinding = entry.faces[f].pendingBinding;
                                if (di->mStochasticSeed)
                                    di->mStochasticRank = di->mMeshBinding.stochasticRank;
                                if (!di->mVertexBuffer)
                                {
                                    di->mOffset = di->mStart = 0;
                                    di->mCount = di->mMeshBinding.slice.indices;
                                    di->mEnd = static_cast<U16>(std::min<U32>(di->mMeshBinding.slice.vertices - 1, 65534u));
                                }
                            }
                        }
                    }
                }
                setEntryReadyState(entry, true);
                if (needsHandoff) mResidentTransitions.insert(vobj);
                entry.lastFailedDisplay.reset();
            }
            else
            {
                ++mCounters.flushFailures;
                LL_WARNS_ONCE("MeshStore") << "Unpublished Placement/Look row detected; keeping volume on fallback buffer" << LL_ENDL;
                teardownVolumeBindingsAndEnsureFallback(entry, drawable);
                entry.dirtyBits |= (kDirtyPlacement | kDirtyLook);
                entry.lastFailedDisplay = curDisplay;
                mDeferredNextDisplay.push_back(vobj);
            }
        }
    }

    // S1: Incremental O(dirty actors) atomic readiness evaluation without per-face mGLMp scans!
    void evaluateDirtyActors() noexcept
    {
        if (mDirtyActors.empty())
        {
            updateSummaryCounters();
            return;
        }

        std::unordered_set<const LLVOAvatar*> batch;
        batch.swap(mDirtyActors);

        for (const LLVOAvatar* actor : batch)
        {
            const auto prevIt = mActorReady.find(actor);
            const bool wasReady = (prevIt != mActorReady.end() && prevIt->second);

            auto volSetIt = mActorVolumes.find(actor);
            if (!actor || volSetIt == mActorVolumes.end() || volSetIt->second.empty() || actor->isDead())
            {
                if (wasReady && mReadyActorCount > 0) --mReadyActorCount;
                mActorReady.erase(actor);
                if (!actor || volSetIt != mActorVolumes.end()) ++mCounters.pose.missingActor;
                continue;
            }

            bool ok = true;
            std::unordered_set<const LLMeshSkinInfo*> verified;
            for (LLVOVolume* vobj : volSetIt->second)
            {
                // Every drawable part of a wearer participates, including rigid
                // shoes and accessories. Only skinned parts require a palette.
                if (!vobj || vobj->isDead() || !vobj->mDrawable.notNull() || !eligibleVolume(vobj) || vobj->isNoLOD())
                {
                    continue;
                }
                LLDrawable* drw = vobj->mDrawable.get();
                const S32 nf = drw->getNumFaces();
                bool hasGeometry = false;
                for (S32 f = 0; f < nf; ++f)
                {
                    const LLFace* facep = drw->getFace(f);
                    if (!facep || facep->getIndicesCount() == 0) continue;
                    hasGeometry = true;
                    if (!facep->isState(LLFace::RIGGED)) continue;
                    const LLMeshSkinInfo* skin = facep->mSkinInfo.get();
                    if (!skin || facep->mAvatar != actor)
                    {
                        ++mCounters.pose.missingSkin;
                        ok = false;
                        break;
                    }
                    if (!verified.insert(skin).second) continue;
                    const std::size_t joints = skin->mJointNames.size();
                    if (joints == 0 || joints > LL_MAX_JOINTS_PER_MESH_OBJECT ||
                        skin->mInvBindMatrix.size() < joints || skin->mJointNums.size() < joints)
                    {
                        ++mCounters.pose.emptyJoints;
                        ok = false;
                        break;
                    }
                    // This is also the palette used by the draw. Resolve
                    // deferred joint numbers once, while a mirror is still
                    // available, and refuse non-finite transforms as a unit.
                    const auto& pose = facep->mAvatar->updateSkinInfoMatrixPalette(skin);
                    if (!skin->mJointNumsInitialized || pose.mFrame != gFrameCount ||
                        pose.mGLMp.size() != joints * 12 ||
                        !std::all_of(pose.mGLMp.begin(), pose.mGLMp.end(),
                                     [](float x) { return std::isfinite(x); }))
                    {
                        ++mCounters.pose.nonfiniteTransform;
                        ok = false;
                        break;
                    }
                    ++mCounters.pose.verifiedVisits;
                }
                if (!ok) break;
                if (!hasGeometry) continue;

                auto vit = mVolumes.find(vobj);
                if (vit == mVolumes.end() || !vit->second.ready)
                {
                    ok = false;
                    break;
                }
            }

            mActorReady[actor] = ok;
            if (ok && !wasReady)
            {
                ++mReadyActorCount;
                mResidentTransitions.insert(volSetIt->second.begin(), volSetIt->second.end());
            }
            else if (!ok && wasReady && mReadyActorCount > 0) --mReadyActorCount;
        }

        updateSummaryCounters();
    }

    void updateSummaryCounters() noexcept
    {
        mCounters.registeredVolumes = mVolumes.size();
        mCounters.readyVolumes = mReadyVolumeCount;
        mCounters.readyStaticVolumes = mReadyStaticVolumeCount;
        mCounters.readyRiggedActors = mReadyActorCount;
    }

public:
    void resetAll() noexcept
    {
        auto* rt = llgeometry::meshRuntime();
        for (auto& kv : mVolumes)
        {
            releaseVolumeGpuResources(rt, kv.second, /*allowRebuild=*/false);
        }
        mVolumes.clear();
        mResidentTransitions.clear();
        mDirtyQueue.clear();
        mNewArrivals.clear();
        mDeferredNextDisplay.clear();
        mGltfAssetSubscribers.clear();
        mGltfPtrSubscribers.clear();
        mRegionSlots.clear();
        mSlotRegions.fill(nullptr);
        mActorVolumes.clear();
        mDirtyActors.clear();
        mActorReady.clear();
        mHasBumpLightRay = false;
        mInOuterDisplayPrepared = false;
        mBudget = {};
        mProcessingPlacement = false;
        mReadyVolumeCount = 0;
        mReadyStaticVolumeCount = 0;
        mReadyActorCount = 0;
        updateSummaryCounters();
    }

    void markVolume(LLVOVolume* volume, std::uint32_t bits) noexcept
    {
        if (!on_main_thread() || !volume || volume->isDead()) return;
        if (mProcessingPlacement && bits == kDirtyPlacement) return;
        if (!eligibleVolume(volume)) return;
        auto [it, inserted] = mVolumes.try_emplace(volume);
        if (inserted)
        {
            it->second.volume = volume;
            it->second.objectSerial = nextObjectSerial();
            it->second.dirtyBits = kDirtyAll;
            it->second.isNewlyCreated = true;
            syncActorAssociation(it->second, resolveVolumeActor(volume));
        }
        enqueueDirty(it->second, bits);
    }

    void removeVolume(LLVOVolume* volume) noexcept
    {
        if (!on_main_thread() || !volume) return;
        auto it = mVolumes.find(volume);
        if (it == mVolumes.end()) return;
        releaseVolumeGpuResources(llgeometry::meshRuntime(), it->second);
        mVolumes.erase(it);
        updateSummaryCounters();
    }

    void markFace(LLFace* face, std::uint32_t bits) noexcept
    {
        if (!on_main_thread() || !face) return;
        LLViewerObject* obj = face->getViewerObject();
        if (!obj || obj->isDead() || obj->getPCode() != LL_PCODE_VOLUME) return;
        markVolume(static_cast<LLVOVolume*>(obj), bits);
    }

    void onMediaNotification(LLFace* face) noexcept
    {
        if (!on_main_thread() || !face) return;
        ++mCounters.mediaNotifications;
        markFace(face, kDirtyLook | kDirtyMedia);
    }

    void onVolumeMediaNotification(LLVOVolume* volume) noexcept
    {
        if (!on_main_thread() || !volume) return;
        ++mCounters.mediaNotifications;
        markVolume(volume, kDirtyLook | kDirtyMedia);
    }

    void onGltfAssetResolved(const LLUUID& assetId) noexcept
    {
        if (!on_main_thread() || assetId.isNull()) return;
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
        if (!on_main_thread() || !mat) return;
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
        if (!on_main_thread()) return;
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
        if (!on_main_thread()) return;
        auto* rt = llgeometry::meshRuntime();
        if (!rt) return;

        mInOuterDisplayPrepared = true;
        mNewArrivals.clear();
        const std::uint32_t curDisplay = rt->displaySerial();

        // Re-enqueue volumes deferred from the previous display once at the start of this outer display.
        if (!mDeferredNextDisplay.empty())
        {
            std::vector<LLVOVolume*> prevDeferred;
            prevDeferred.swap(mDeferredNextDisplay);
            for (LLVOVolume* v : prevDeferred)
            {
                auto it = mVolumes.find(v);
                if (it == mVolumes.end()) continue;
                if (it->second.lastFailedDisplay == curDisplay)
                {
                    // A group can prepare before this display's outer sync.
                    // Preserve its retry even if no new invalidation occurs.
                    mDeferredNextDisplay.push_back(v);
                }
                else
                {
                    enqueueDirty(it->second, it->second.dirtyBits ? it->second.dirtyBits : kDirtyAll);
                }
            }
        }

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

        // A rigid attachment follows its parent through the placement row.
        // Only a fully skinned part can get all motion from the palette.
        for (auto& kv : mVolumes)
        {
            if (kv.second.cachedActor && kv.second.exclusivelySkinned && kv.second.placementSlot) continue;
            LLVOVolume* v = kv.second.volume;
            if (v && !v->isDead() && v->mDrawable.notNull() && v->mDrawable->isActive())
            {
                enqueueDirty(kv.second, kDirtyPlacement);
            }
        }

        if (!mDirtyQueue.empty())
        {
            std::vector<LLVOVolume*> queue;
            queue.swap(mDirtyQueue);
            std::vector<LLVOVolume*> staged;
            staged.reserve(queue.size());
            mBudget.begin(curDisplay);

            for (LLVOVolume* vobj : queue)
            {
                auto it = mVolumes.find(vobj);
                if (it == mVolumes.end()) continue;
                it->second.queuedDirty = false;
                it->second.queuedNewArrival = false;
                if (it->second.lastFailedDisplay == curDisplay)
                {
                    mDeferredNextDisplay.push_back(vobj);
                    continue;
                }
                const auto outcome = stageOneVolume(*rt, vobj, mLastBumpLightRay, curDisplay);
                if (outcome == VolumeProcessOutcome::StagedForCommit)
                {
                    staged.push_back(vobj);
                }
                else if (outcome == VolumeProcessOutcome::DeferredNextDisplay)
                {
                    mDeferredNextDisplay.push_back(vobj);
                }
            }

            if (!staged.empty())
            {
                flushAndCommitStagedVolumes(*rt, staged, curDisplay);
            }
            else
            {
                rt->flushTablesBeforeFirstView(/*allowCurrentReserve=*/true);
            }
        }
        else
        {
            rt->flushTablesBeforeFirstView(/*allowCurrentReserve=*/true);
        }

        evaluateDirtyActors();

        // A group built before a deferred upload completed may have several
        // faces in one legacy draw. It cannot be relabelled with one slice.
        // Queue one repack after the group queue unlocks, never during a
        // nested view. A ready group with no remaining VBO needs no work.
        for (auto* volume : mResidentTransitions)
        {
            if (!isVolumeReady(volume) || !eligibleVolume(volume) || volume->isNoLOD()) continue;
            auto* drawable = volume->mDrawable.get();
            if (!drawable || drawable->isDead()) continue;
            auto* group = drawable->getSpatialGroup();
            if (!group || group->isDead() || group->isHUDGroup() ||
                group->hasState(LLSpatialGroup::GEOM_DIRTY)) continue;
            for (S32 f = 0; f < drawable->getNumFaces(); ++f)
            {
                auto* face = drawable->getFace(f);
                if (face && face->getVertexBuffer() && llmeshdraw::canDrawFaceInAllPasses(*face))
                {
                    group->setState(LLSpatialGroup::GEOM_DIRTY);
                    gPipeline.markRebuild(group);
                    break;
                }
            }
        }
        mResidentTransitions.clear();
    }

    // S1: Targeted single-group preparation for LLVolumeGeometryManager::rebuildGeom(group).
    // Never drains mDirtyQueue or scans mVolumes outside this spatial group!
    void prepareSingleGroup(LLSpatialGroup* group) noexcept
    {
        if (!on_main_thread() || !group || group->isDead() || group->isHUDGroup()) return;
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

        const std::uint32_t curDisplay = rt->displaySerial();
        std::vector<LLVOVolume*> staged;
        mBudget.begin(curDisplay);
        bool attempted = false;

        for (auto it = group->getDataBegin(); it != group->getDataEnd(); ++it)
        {
            LLDrawable* drw = (LLDrawable*)((*it)->getDrawable());
            if (!drw || drw->isDead()) continue;
            LLVOVolume* vobj = drw->getVOVolume();
            if (!vobj || vobj->isDead() || !eligibleVolume(vobj)) continue;

            auto [vit, inserted] = mVolumes.try_emplace(vobj);
            if (inserted)
            {
                vit->second.volume = vobj;
                vit->second.objectSerial = nextObjectSerial();
                vit->second.dirtyBits = kDirtyAll;
                vit->second.isNewlyCreated = true;
                syncActorAssociation(vit->second, resolveVolumeActor(vobj));
            }
            VolumeEntry& entry = vit->second;
            if (entry.permanentGeometryFallback)
            {
                const LLVolume* curVol = vobj->getVolume();
                if (curVol && (entry.lastLod != vobj->getLOD() || entry.lastSculptLevel != curVol->getSculptLevel()))
                {
                    entry.permanentGeometryFallback = false;
                    entry.dirtyBits |= (kDirtyMesh | kDirtyLook);
                }
                else
                {
                    continue;
                }
            }
            if (entry.lastFailedDisplay == curDisplay && !inserted)
            {
                continue;
            }
            if (entry.ready && entry.dirtyBits == kDirtyNone)
            {
                continue;
            }

            attempted = true;
            const auto outcome = stageOneVolume(*rt, vobj, mLastBumpLightRay, curDisplay);
            if (outcome == VolumeProcessOutcome::StagedForCommit)
            {
                staged.push_back(vobj);
            }
            else if (outcome == VolumeProcessOutcome::DeferredNextDisplay)
            {
                mDeferredNextDisplay.push_back(vobj);
            }
        }

        // A rejected edit may still have moved its last complete shape.
        if (attempted) flushAndCommitStagedVolumes(*rt, staged, curDisplay);
        evaluateDirtyActors();
    }

    // S1: Dedicated O(mNewArrivals) mid-display sync before dependent views (returns in O(1) when empty).
    void syncNestedNewArrivals() noexcept
    {
        if (!on_main_thread() || !mInOuterDisplayPrepared || mNewArrivals.empty()) return;
        auto* rt = llgeometry::meshRuntime();
        if (!rt) return;

        const std::uint32_t curDisplay = rt->displaySerial();
        std::vector<LLVOVolume*> arrivals;
        arrivals.swap(mNewArrivals);
        std::vector<LLVOVolume*> staged;
        staged.reserve(arrivals.size());
        mBudget.begin(curDisplay);

        for (LLVOVolume* vobj : arrivals)
        {
            auto it = mVolumes.find(vobj);
            if (it == mVolumes.end()) continue;
            it->second.queuedNewArrival = false;
            if (!it->second.isNewlyCreated || it->second.lastFailedDisplay == curDisplay)
            {
                continue;
            }
            const auto outcome = stageOneVolume(*rt, vobj, mLastBumpLightRay, curDisplay);
            if (outcome == VolumeProcessOutcome::StagedForCommit)
            {
                staged.push_back(vobj);
            }
            else if (outcome == VolumeProcessOutcome::DeferredNextDisplay)
            {
                mDeferredNextDisplay.push_back(vobj);
            }
        }

        flushAndCommitStagedVolumes(*rt, staged, curDisplay);
        evaluateDirtyActors();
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
            if (di.isNull() || !di->mMeshBinding.valid || di->mAvatar.notNull() ||
                !di->mSourceFace || !di->mSourceFace->getDrawable() ||
                di->mSourceFace->getDrawable()->getSpatialGroup() != group)
            {
                return false;
            }
        }

        // The lifetime link gives us the owner without scanning every object
        // or building a second per-group map for each camera turn.
        LLFace::CompareDistanceGreater cmp;
        std::stable_sort(vec.begin(), vec.end(),
                         [&](const auto& a, const auto& b)
                         { return cmp(a->mSourceFace, b->mSourceFace); });
        group->mLastUpdateViewAngle = group->mViewAngle;
        return true;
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
        if (it->second.cachedActor)
        {
            return isActorReady(it->second.cachedActor);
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
                       float nearClip) const noexcept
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

        // Slots 1..15: active regions only (skip unused slots' 4x4 matrix inverse!)
        for (std::size_t s = 1; s < kMaxViewRegions; ++s)
        {
            const LLViewerRegion* region = mSlotRegions[s];
            if (!region)
            {
                std::memcpy(&out.regionModelView[s * 4u], &out.regionModelView[0], 4 * sizeof(Vec4f));
                std::memcpy(&out.regionCombined[s * 4u], &out.regionCombined[0], 4 * sizeof(Vec4f));
                std::memcpy(&out.regionNormal[s * 3u], &out.regionNormal[0], 3 * sizeof(Vec4f));
                continue;
            }
            const glm::mat4 regionMv = glmView * glm::make_mat4(reinterpret_cast<const float*>(region->mRenderMatrix.mMatrix));
            const glm::mat4 regionMvp = glmProj * regionMv;
            storeMat4(&out.regionModelView[s * 4u], regionMv);
            storeMat4(&out.regionCombined[s * 4u], regionMvp);
            storeNormal3(&out.regionNormal[s * 3u], regionMv);
        }

        const auto* rt = llgeometry::meshRuntime();
        out.viewMeta = {rt ? rt->displaySerial() : 0u, 0u, 0u, 0u};
        out.viewParams = {0.f, nearClip, 0.f, 0.f};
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

void prepareGroupVolumes(LLSpatialGroup* group) noexcept
{
    manager().prepareSingleGroup(group);
}

void syncNewArrivalsBeforeView() noexcept
{
    manager().syncNestedNewArrivals();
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
                       float nearClip) noexcept
{
    manager().fillViewBlock(out, cameraViewColMajor16, projectionColMajor16, nearClip);
}

SceneCounters counters() noexcept
{
    return manager().stats();
}

#endif // LL_HAS_GL46_DEVICE
} // namespace llmeshscene
