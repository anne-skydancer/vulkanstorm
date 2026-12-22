// SPDX-License-Identifier: GPL-3.0-or-later
#include "llviewerprecompiledheaders.h"

#include "llmeshscene.h"
#include "llgeometryplatform.h"

namespace llmeshscene
{
std::atomic<bool> sActive{false};
}

#if !LL_HAS_GL46_DEVICE
namespace llmeshscene
{
void reset() noexcept {}
void noteRebuildActive(LLDrawable*, std::uint32_t) noexcept {}
void noteMovedActive(LLDrawable*) noexcept {}
void noteTexturedActive(LLDrawable*) noexcept {}
void noteGeometryBuiltActive(LLDrawable*) noexcept {}
void noteAgentShiftActive() noexcept {}
void unregisterVolumeActive(LLVOVolume*) noexcept {}
void notifyFaceDirtyActive(LLFace*) noexcept {}
void notifyFaceAnimatedActive(LLFace*) noexcept {}
void notifyGltfBaseResolvedActive(const LLUUID&) noexcept {}
void notifyGltfMaterialInstanceChangedActive(const LLGLTFMaterial*) noexcept {}
void prepareDisplay() noexcept {}
bool faceReady(const LLFace*) noexcept { return false; }
Stats stats() noexcept { return {}; }
} // namespace llmeshscene
#else

#include "lldrawable.h"
#include "lldrawpool.h"
#include "llface.h"
#include "llfetchedgltfmaterial.h"
#include "llgeometrydevice.h"
#include "llmaterial.h"
#include "llmeshgl46.h"
#include "llmeshjournal.h"
#include "llmeshrecords.h"
#include "llmeshscenelogic.h"
#include "llprojectorshadowpool.h"
#include "llshadowdirtyfeed.h"
#include "llshadowownership.h"
#include "llstochasticlayerrank.h"
#include "llstochasticstate.h"
#include "lltextureentry.h"
#include "llthread.h"
#include "lltimer.h"
#include "llviewercontrol.h"
#include "llviewerobjectlist.h"
#include "llvolume.h"
#include "llvovolume.h"

#include <algorithm>
#include <unordered_set>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace llmeshscene
{
namespace
{
using namespace render;
using namespace render::mesh;
using namespace render::mesh_records;
using namespace render::slabs;
using Runtime = llgeometry::gl46::GlMeshRuntime;
using Volume = const LLVOVolume*;

constexpr std::uint32_t kAllBits = kDirtyPlacement | kDirtyLook | kDirtyMesh;

struct PbrChannelUv
{
    float scaleX{1.f}, scaleY{1.f}, rotation{0.f}, offsetX{0.f}, offsetY{0.f};
};

void packPbrTransforms(LookRecord& look, const std::array<PbrChannelUv, 4>& ch) noexcept
{
    look.cosineMask = {ch[0].scaleX, ch[0].scaleY, ch[0].rotation, ch[1].rotation};
    look.sineBump = {ch[2].rotation, ch[3].rotation, ch[3].offsetX, ch[3].offsetY};
    look.transform[0] = {ch[0].offsetX, ch[0].offsetY, ch[1].scaleX, ch[1].scaleY};
    look.transform[1] = {ch[1].offsetX, ch[1].offsetY, ch[2].scaleX, ch[2].scaleY};
    look.transform[2] = {ch[2].offsetX, ch[2].offsetY, ch[3].scaleX, ch[3].scaleY};
}

LLMatrix3 upper3x3(const LLMatrix4& m) noexcept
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

bool faceEntersBlendedStochastic(const LLFace* facep, const LLTextureEntry* tep) noexcept
{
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

constexpr std::uint64_t rowKey(RowRef r) noexcept { return (std::uint64_t(r.slab) << 32) | r.row; }

// Each counter is announced once, at its first increment. Deferrals that are the normal way a login settles
// (the upload budget, a drawable still rebuilding) are not warnings; they show in the periodic summary.
void announceCounter(void*, Counter counter, std::uint64_t) noexcept
{
    if (counter == Counter::arrivalDeferred || counter == Counter::arrivalWaitsForRebuild)
    {
        return;
    }
    switch (counter)
    {
#define X(name)                                                                              \
    case Counter::name:                                                                      \
    {                                                                                        \
        LL_WARNS_ONCE("MeshStore") << "mesh store counter " #name " was raised" << LL_ENDL; \
        break;                                                                               \
    }
        RENDER_MESH_COUNTERS(X)
#undef X
    default:
        break;
    }
}

// The pure readers of the viewer state: the scene writes through them and the sweep checks the device with them.

// The placement of a volume, or false when it has no drawable. An animated child briefly asks the object for its
// world transform and restores it, as the legacy path does.
bool computePlacement(const LLVOVolume* v, std::uint32_t serial, PlacementInput& in) noexcept
{
    LLVOVolume* vobj = const_cast<LLVOVolume*>(v);
    LLDrawable* drawable = vobj->mDrawable.get();
    if (!drawable)
    {
        return false;
    }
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
    bool agentSpace = false;
    if (animatedChild || drawable->isActive())
    {
        agentSpace = true;
        model *= animatedChild ? drawable->getWorldMatrix() : drawable->getRenderMatrix();
        LLMatrix4 invT = model;
        invT.invert();
        invT.transpose();
        normalMat = upper3x3(invT);
    }
    for (int c = 0; c < 4; ++c)
    {
        for (int r = 0; r < 4; ++r) in.model[4 * c + r] = model.mMatrix[c][r];
    }
    for (int c = 0; c < 3; ++c)
    {
        for (int r = 0; r < 3; ++r) in.normal[3 * c + r] = normalMat.mMatrix[c][r];
    }
    const LLVector3 planarScale = vobj->isVolumeGlobal() ? LLVector3(1.f, 1.f, 1.f) : vobj->getScale();
    in.scale = {planarScale.mV[0], planarScale.mV[1], planarScale.mV[2]};
    in.objectSerial = serial;
    in.flags = kPlacementValid | (agentSpace ? kPlacementAgentSpace : 0u) | (drawable->isActive() ? kPlacementActive : 0u);
    return true;
}

// H21: the sibling layer ranks of the object, from the volume in ascending TE order, before any culling.
std::vector<std::uint8_t> computeRanks(const LLVOVolume* v, std::size_t n) noexcept
{
    std::vector<std::uint8_t> ranks(n, 0);
    const LLDrawable* drawable = v->mDrawable.get();
    const LLVolume* vol = v->getVolume();
    std::vector<std::size_t> eligibleFaces;
    std::vector<LLStochasticLayerRank::Box> boxes;
    for (std::size_t f = 0; f < n; ++f)
    {
        const LLFace* facep = drawable->getFace(static_cast<S32>(f));
        const LLTextureEntry* tep = v->getTE(static_cast<S32>(f));
        const LLVolumeFace& vf = vol->getVolumeFace(static_cast<S32>(f));
        if (facep && tep && vf.mExtents && faceEntersBlendedStochastic(facep, tep))
        {
            const float* lo = vf.mExtents[0].getF32ptr();
            const float* hi = vf.mExtents[1].getF32ptr();
            eligibleFaces.push_back(f);
            boxes.push_back({{lo[0], lo[1], lo[2]}, {hi[0], hi[1], hi[2]}});
        }
    }
    if (!eligibleFaces.empty())
    {
        LLStochasticLayerRank::assign(
            eligibleFaces.size(), [&](std::size_t i) { return boxes[i]; },
            [&](std::size_t i, std::uint8_t r) { ranks[eligibleFaces[i]] = r; });
    }
    return ranks;
}

LookRecord computeLook(const LLVOVolume* vobj, std::uint32_t serial, S32 faceIdx, const LLFace* facep,
                       const LLTextureEntry* tep, std::uint8_t rank) noexcept
{
    const auto* gltfMat = static_cast<const LLFetchedGLTFMaterial*>(tep->getGLTFRenderMaterial());
    const LLMaterial* legacyMat = gltfMat ? nullptr : tep->getMaterialParams().get();
    if (legacyMat && legacyMat->isEmpty())
    {
        legacyMat = nullptr;
    }

    LookRecord look{};
    std::uint32_t flags = 0;
    if (tep->getTexGen() == LLTextureEntry::TEX_GEN_PLANAR) flags |= kLookPlanar;
    if (tep->getFullbright()) flags |= kLookFullbright;
    if (facep->hasMedia()) flags |= kLookHasMedia;

    if (facep->isState(LLFace::TEXTURE_ANIM) && facep->mTextureMatrix && !gltfMat)
    {
        flags |= kLookTexAnim;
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

    if (gltfMat)
    {
        flags |= kLookIsPbr;
        if (gltfMat->mDoubleSided) flags |= kLookDoubleSided;
        if (gltfMat->mAlphaMode == LLGLTFMaterial::ALPHA_MODE_MASK) flags |= kLookAlphaMask;
        if (gltfMat->mAlphaMode == LLGLTFMaterial::ALPHA_MODE_BLEND) flags |= kLookAlphaBlend;
        std::array<PbrChannelUv, 4> uv{};
        for (std::size_t ch = 0; ch < 4; ++ch)
        {
            const auto& tx = gltfMat->mTextureTransform[ch];
            uv[ch] = {tx.mScale.mV[0], tx.mScale.mV[1], tx.mRotation, tx.mOffset.mV[0], tx.mOffset.mV[1]};
        }
        packPbrTransforms(look, uv);
    }
    else
    {
        float s0 = 1.f, t0 = 1.f, o0 = 0.f, p0 = 0.f, r0 = 0.f;
        tep->getScale(&s0, &t0);
        tep->getOffset(&o0, &p0);
        tep->getRotation(&r0);
        std::uint32_t chMask = 1u;
        look.transform[0] = {s0, t0, o0, p0};
        const float c0 = std::cos(r0), sn0 = std::sin(r0);
        float c1 = c0, sn1 = sn0, c2 = c0, sn2 = sn0;
        if (legacyMat)
        {
            flags |= kLookMultiUV;
            if (legacyMat->getDiffuseAlphaMode() == LLMaterial::DIFFUSE_ALPHA_MODE_MASK) flags |= kLookAlphaMask;
            if (legacyMat->getDiffuseAlphaMode() == LLMaterial::DIFFUSE_ALPHA_MODE_BLEND) flags |= kLookAlphaBlend;
            float nsx = 1.f, nsy = 1.f, nox = 0.f, noy = 0.f;
            legacyMat->getNormalRepeat(nsx, nsy);
            legacyMat->getNormalOffset(nox, noy);
            c1 = std::cos(legacyMat->getNormalRotation());
            sn1 = std::sin(legacyMat->getNormalRotation());
            look.transform[1] = {nsx, nsy, nox, noy};
            chMask |= 2u;
            float ssx = 1.f, ssy = 1.f, sox = 0.f, soy = 0.f;
            legacyMat->getSpecularRepeat(ssx, ssy);
            legacyMat->getSpecularOffset(sox, soy);
            c2 = std::cos(legacyMat->getSpecularRotation());
            sn2 = std::sin(legacyMat->getSpecularRotation());
            look.transform[2] = {ssx, ssy, sox, soy};
            chMask |= 4u;
        }
        else
        {
            look.transform[1] = look.transform[0];
            look.transform[2] = look.transform[0];
        }
        // The private bump UV stream is stage 5C: hasPrivateBump stays 0 and kLookPrivateBumpUV unset.
        look.cosineMask = {c0, c1, c2, static_cast<float>(chMask)};
        look.sineBump = {sn0, sn1, sn2, 0.0f};
    }

    LLColor4U tint;
    if (gltfMat)
    {
        tint = LLColor4U(LLColor4(gltfMat->mBaseColor));
    }
    else
    {
        tint = LLColor4U(tep->getColor());
        const bool inAlphaPool = (facep->getPoolType() == LLDrawPool::POOL_ALPHA);
        if (!inAlphaPool && (!legacyMat || legacyMat->getSpecularID().isNull()))
        {
            static constexpr float kShinyLut[4] = {0.f, 0.25f, 0.5f, 0.75f};
            tint.mV[3] = static_cast<U8>(kShinyLut[tep->getShiny() & 3] * 255.f);
        }
    }
    const U8 glowByte = static_cast<U8>(llclamp(static_cast<S32>(tep->getGlow() * 255.f), 0, 255));
    const LLColor4U glow(0, 0, 0, glowByte);
    std::uint32_t tintPacked = 0, glowPacked = 0;
    std::memcpy(&tintPacked, tint.mV, 4);
    std::memcpy(&glowPacked, glow.mV, 4);

    // The alpha cutoff lives in Look.extra.y, never in a view block.
    const float alphaCutoff = gltfMat
        ? ((gltfMat->mAlphaMode == LLGLTFMaterial::ALPHA_MODE_MASK) ? gltfMat->mAlphaCutoff : -1.f)
        : (legacyMat ? (legacyMat->getAlphaMaskCutoff() * (1.f / 255.f)) : 0.5f);
    const std::uint32_t seed = LLStochasticEngine::faceSeed(vobj->getID().mData, std::uint32_t(faceIdx), 0);
    look.packed = {tintPacked, glowPacked, flags,
                   packLookRankMeta(rank, static_cast<std::uint8_t>(faceIdx), tep->getShiny(), tep->getBumpmap())};
    look.extra = {0u, std::bit_cast<std::uint32_t>(alphaCutoff), seed,
                  (serial & 0x00FFFFFFu) | (std::uint32_t(faceIdx & 0xFF) << 24)};
    return look;
}

// Positions (xyz, 1) and shading (normal4, tangent4, uv4) of a static face, built into the caller's buffers.
// A face without tangents gets them from a private copy: the shared volume is never modified.
bool buildSource(const LLVolumeFace& vf, std::vector<float>& positions, std::vector<float>& shading)
{
    const LLVector4a* tangents = vf.mTangents;
    const LLVector4a* normals = vf.mNormals;
    LLVolumeFace generated;
    if (!tangents)
    {
        // createTangents also normalizes the normals of the face it runs on. The legacy path runs it on the shared
        // face later, so the private copy's normals are what the shared face will hold: reading the copy keeps the
        // store equal to the volume before and after that happens.
        generated = vf;
        generated.createTangents();
        tangents = generated.mTangents;
        normals = generated.mNormals;
        if (!tangents)
        {
            return false;
        }
    }
    const std::size_t n = static_cast<std::size_t>(vf.mNumVertices);
    positions.resize(n * 4u);
    shading.resize(n * 12u);
    for (std::size_t i = 0; i < n; ++i)
    {
        const float* pp = vf.mPositions[i].getF32ptr();
        const float* nn = normals[i].getF32ptr();
        const float* tt = tangents[i].getF32ptr();
        float* p = &positions[4 * i];
        float* s = &shading[12 * i];
        p[0] = pp[0]; p[1] = pp[1]; p[2] = pp[2]; p[3] = 1.0f;
        s[0] = nn[0]; s[1] = nn[1]; s[2] = nn[2]; s[3] = 0.0f;
        s[4] = tt[0]; s[5] = tt[1]; s[6] = tt[2]; s[7] = tt[3];
        s[8] = vf.mTexCoords ? vf.mTexCoords[i].mV[0] : 0.0f;
        s[9] = vf.mTexCoords ? vf.mTexCoords[i].mV[1] : 0.0f;
        s[10] = 0.0f;
        s[11] = 0.0f;
    }
    return true;
}

bool pending(const LLDrawable* d) noexcept
{
    // The drawable's rebuild has not run (or is still queued): what the journal would read is not final.
    return d->isState(LLDrawable::IN_REBUILD_Q) || d->isNew();
}

// What of the face's content a cached key was made from. A face whose volume, data pointers, counts and detail are
// unchanged, and that no rebuild touched since, keeps its key without hashing again.
struct Fingerprint
{
    const void* volume{};
    const void* positions{};
    const void* indices{};
    S32 vertices{};
    S32 indexCount{};
    std::uint32_t detailBits{};
    bool operator==(const Fingerprint&) const = default;
};

struct FaceState
{
    render::scene::FaceSlot slot;      // the slice this face holds (A2)
    Key key{};                 // the content key last computed, bound or not
    Fingerprint print{};
    bool keyValid{};
    bool invalid{};                    // the store refused this content: not tried again until it changes
    RowRef look{};
    LookRecord lookRec{};
    BindingTable::Id binding{};
    std::uint8_t rank{};
};

struct VolumeEntry
{
    Volume volume{};
    RowRef placement{};
    PlacementTracker tracker;
    std::uint32_t serial{};
    std::uint32_t epoch{1};
    std::uint32_t settleBits{};          // what to redo once the drawable has finished its rebuild
    bool meshStale{true};                // the faces may have new content: hash them again
    bool fixedCaster{};
    std::optional<llprojectorpool::Aabb> bounds;
    std::vector<std::uint32_t> faceDirty; // faces whose animation matrix moved
    std::vector<FaceState> faces;
};

// Which hook marked a volume: the five-second line shows the totals so a store that never settles can be attributed.
enum class Hook : std::uint8_t { Rebuild, Moved, Linkset, Textured, FaceDirty, FaceAnimated, Gltf, GeometryBuilt, Shift, Scan, Count };
constexpr const char* kHookNames[] = {"rebuild", "moved", "linkset", "textured", "faceDirty", "faceAnimated", "gltf",
                                      "geometryBuilt", "shift", "scan"};
static_assert(sizeof(kHookNames) / sizeof(kHookNames[0]) == std::size_t(Hook::Count));

struct LookOwner
{
    VolumeEntry* entry{};
    std::uint32_t face{};
};

bool sameBounds(const std::optional<llprojectorpool::Aabb>& a, const std::optional<llprojectorpool::Aabb>& b) noexcept
{
    if (a.has_value() != b.has_value())
    {
        return false;
    }
    return !a || std::memcmp(&*a, &*b, sizeof(*a)) == 0;
}

class Scene final
{
    Counters mCounters;
    Journal<Volume> mJournal{mCounters};
    SubscriberIndex<LLUUID, Volume> mGltfIds;
    SubscriberIndex<const LLGLTFMaterial*, Volume> mGltfPtrs;
    BindingTable mBindings;
    std::unordered_map<Volume, VolumeEntry> mVolumes;
    std::unordered_map<std::uint64_t, VolumeEntry*> mPlacementOwner;
    std::unordered_map<std::uint64_t, LookOwner> mLookOwner;
    std::uint32_t mNextSerial{1};
    std::uint32_t mDisplay{0};
    std::uint64_t mRowsPublished{};
    std::array<std::uint64_t, std::size_t(Hook::Count)> mMarks{};
    std::uint64_t mPlacementsDirtied{}, mLooksDirtied{};
    std::uint64_t mIneligibleVolumes{};               // distinct volumes the store does not take
    std::unordered_set<Volume> mIneligible;            // counted once, forgotten when the volume dies
    std::unordered_map<Volume, std::uint32_t> mHot;    // rows dirtied per volume in the current report window
    std::uint64_t mRowsCarried{};
    std::vector<float> mPositions, mShading;
    std::vector<Volume> mDoomed;
    std::mutex mOffThreadLock;
    std::vector<Volume> mOffThreadDead; // volumes destroyed away from the main thread, applied at the next publication
    bool mOpenFailed{};
    double mLastReport{};
    std::uint64_t mReportedTotal{};
    LLUUID mOffender;                   // the first volume that raised a refusal counter
    const char* mOffenderWhy{};

    void blame(Volume v, const char* why) noexcept
    {
        if (!mOffenderWhy && v)
        {
            mOffender = v->getID();
            mOffenderWhy = why;
        }
    }

    // ---- eligibility ----

    // A volume the store takes in 5A: loaded, a drawable, not rigged and not flexible.
    static bool eligible(const LLVOVolume* v) noexcept
    {
        return v && !v->isDead() && v->mDrawable.notNull() && !v->mDrawable->isDead() && v->getVolume() &&
               !v->isRiggedMesh() && !v->isFlexible();
    }

    // A volume the store does not take is counted once, when it first shows up, never again for every touch.
    void noteIneligible(Volume v, const char* why)
    {
        if (mIneligible.insert(v).second)
        {
            mCounters.bump(Counter::volumeIneligible);
            ++mIneligibleVolumes;
            blame(v, why);
        }
    }

    void noteDirtied(Volume v, bool placement)
    {
        ++(placement ? mPlacementsDirtied : mLooksDirtied);
        ++mHot[v];
    }

    // ---- the CPU copies of the rows are charged to the ledger ----

    static bool charge(Runtime& rt, std::uint64_t bytes) noexcept
    {
        auto r = rt.ledger().tryReserve(MemoryDomain::SceneCopies, bytes);
        if (!r)
        {
            rt.counters().bump(Counter::rowRefusedBudget);
            return false;
        }
        r.commit();
        return true;
    }

    static void uncharge(Runtime& rt, std::uint64_t bytes) noexcept
    {
        rt.ledger().retire(MemoryDomain::SceneCopies, bytes, 0);
    }

    // ---- bindings and rows ----

    void publishBinding(const VolumeEntry& e, FaceState& fs)
    {
        const Binding b{fs.slot.slice, e.placement, fs.look};
        if (!fs.binding)
        {
            fs.binding = mBindings.add(b);
        }
        else if (Binding* cur = mBindings.get(fs.binding))
        {
            *cur = b;
        }
    }

    void releaseFace(Runtime& rt, FaceState& fs)
    {
        const Serial last = rt.lastUseSerial();
        if (fs.slot.slice)
        {
            rt.store().release(fs.slot.slice, last);
        }
        if (fs.look)
        {
            mLookOwner.erase(rowKey(fs.look));
            rt.looks().release(fs.look, last);
            uncharge(rt, sizeof(LookRecord));
        }
        if (fs.binding)
        {
            mBindings.remove(fs.binding);
        }
        fs = FaceState{};
    }

    void syncFaceCount(Runtime& rt, VolumeEntry& e, std::size_t count)
    {
        while (e.faces.size() > count)
        {
            releaseFace(rt, e.faces.back());
            e.faces.pop_back();
        }
        e.faces.resize(count);
    }

    // The old box is dirtied only when the caster really left it (H18); a first registration pushes nothing.
    void refreshBounds(VolumeEntry& e, bool push)
    {
        LLVOVolume* vobj = const_cast<LLVOVolume*>(e.volume);
        LLDrawable* drawable = vobj->mDrawable.get();
        e.fixedCaster = drawable && llproxy::fixedWorldObject(vobj);
        std::optional<llprojectorpool::Aabb> after;
        llprojectorpool::Aabb box{};
        if (e.fixedCaster && LLShadowDirtyFeed::extentsOf(drawable, box))
        {
            after = box;
        }
        if (push && !sameBounds(e.bounds, after))
        {
            invalidateCasterBounds(e.bounds, after, true,
                [](const llprojectorpool::Aabb& b) { LLShadowDirtyFeed::pushBox(b, llprojectorpool::Cause::Edit); });
        }
        e.bounds = after;
    }

    // `noPush` is set when the whole scene is dropped (cleanup, toggle off): nothing is edited then.
    void retire(Runtime* rt, VolumeEntry& e, bool pushBounds)
    {
        mGltfIds.remove(e.volume);
        mGltfPtrs.remove(e.volume);
        if (pushBounds && e.bounds)
        {
            LLShadowDirtyFeed::pushBox(*e.bounds, llprojectorpool::Cause::Edit); // H18: the box it leaves
        }
        e.bounds.reset();
        if (rt)
        {
            for (FaceState& fs : e.faces)
            {
                releaseFace(*rt, fs);
            }
            if (e.placement)
            {
                mPlacementOwner.erase(rowKey(e.placement));
                rt->placements().release(e.placement, rt->lastUseSerial());
                uncharge(*rt, sizeof(PlacementRecord));
            }
        }
        else
        {
            for (FaceState& fs : e.faces)
            {
                if (fs.look) mLookOwner.erase(rowKey(fs.look));
                if (fs.binding) mBindings.remove(fs.binding);
            }
            if (e.placement) mPlacementOwner.erase(rowKey(e.placement));
        }
        mJournal.forget(e.volume);
    }

    void drop(Runtime* rt, Volume v, bool pushBounds)
    {
        mHot.erase(v); // the report dereferences these
        auto it = mVolumes.find(v);
        if (it == mVolumes.end())
        {
            return;
        }
        retire(rt, it->second, pushBounds);
        mVolumes.erase(it);
    }

    // ---- placement ----

    bool updatePlacement(Runtime& rt, VolumeEntry& e)
    {
        PlacementInput in;
        if (!computePlacement(e.volume, e.serial, in))
        {
            return false;
        }
        const bool changed = e.tracker.update(in, mDisplay, e.epoch);
        const bool first = !e.placement;
        if (first)
        {
            if (!charge(rt, sizeof(PlacementRecord)))
            {
                mJournal.mark(e.volume, kDirtyPlacement); // counted; retried next frame
                return false;
            }
            e.placement = rt.placements().acquire();
            if (!e.placement)
            {
                uncharge(rt, sizeof(PlacementRecord));
                mJournal.mark(e.volume, kDirtyPlacement);
                return false;
            }
            mPlacementOwner[rowKey(e.placement)] = &e;
            for (FaceState& fs : e.faces)
            {
                if (fs.binding) publishBinding(e, fs);
            }
        }
        else if (changed)
        {
            rt.placements().markDirty(e.placement);
            noteDirtied(e.volume, true);
        }
        if (first || changed)
        {
            refreshBounds(e, !first);
        }
        return true;
    }

    // ---- looks ----

    void refreshGltfSubscriptions(const VolumeEntry& e)
    {
        const LLVOVolume* v = e.volume;
        std::vector<LLUUID> ids;
        std::vector<const LLGLTFMaterial*> ptrs;
        const S32 numTes = v->getNumTEs();
        for (S32 i = 0; i < numTes; ++i)
        {
            const LLTextureEntry* te = v->getTE(i);
            if (!te)
            {
                continue;
            }
            const LLGLTFMaterial* base = te->getGLTFMaterial();
            const LLUUID matId = te->getMaterialID().asUUID();
            if (base)
            {
                ptrs.push_back(base);
            }
            if (matId.notNull() && (base != nullptr || te->getGLTFRenderMaterial() != nullptr))
            {
                ids.push_back(matId);
            }
        }
        mGltfIds.set(e.volume, ids);
        mGltfPtrs.set(e.volume, ptrs);
    }

    void updateFaceLook(Runtime& rt, VolumeEntry& e, std::size_t f)
    {
        const LLVOVolume* vobj = e.volume;
        const LLFace* facep = vobj->mDrawable->getFace(static_cast<S32>(f));
        const LLTextureEntry* tep = vobj->getTE(static_cast<S32>(f));
        if (!facep || !tep || f >= e.faces.size())
        {
            return; // the face does not exist yet; its creation raises a rebuild, which marks the volume again
        }
        FaceState& fs = e.faces[f];
        const LookRecord rec = computeLook(vobj, e.serial, static_cast<S32>(f), facep, tep, fs.rank);
        if (!fs.look)
        {
            if (!charge(rt, sizeof(LookRecord)))
            {
                mJournal.mark(e.volume, kDirtyLook);
                return;
            }
            fs.look = rt.looks().acquire();
            if (!fs.look)
            {
                uncharge(rt, sizeof(LookRecord));
                mJournal.mark(e.volume, kDirtyLook);
                return;
            }
            mLookOwner[rowKey(fs.look)] = {&e, static_cast<std::uint32_t>(f)};
            fs.lookRec = rec;
            publishBinding(e, fs);
        }
        else if (!(rec == fs.lookRec))
        {
            fs.lookRec = rec;
            rt.looks().markDirty(fs.look);
            noteDirtied(e.volume, false);
        }
    }

    void updateLooks(Runtime& rt, VolumeEntry& e)
    {
        const LLVOVolume* vobj = e.volume;
        const std::size_t count = std::min<std::size_t>({e.faces.size(), std::size_t(vobj->mDrawable->getNumFaces()),
                                                         std::size_t(vobj->getNumTEs()), std::size_t(vobj->getVolume()->getNumVolumeFaces())});
        const std::vector<std::uint8_t> ranks = computeRanks(vobj, count);
        for (std::size_t f = 0; f < count; ++f)
        {
            e.faces[f].rank = ranks[f];
        }
        refreshGltfSubscriptions(e);
        for (std::size_t f = 0; f < count; ++f)
        {
            updateFaceLook(rt, e, f);
        }
        e.faceDirty.clear();
    }

    // ---- the work of one volume ----

    void rows(Runtime& rt, Volume v, std::uint32_t bits)
    {
        auto it = mVolumes.find(v);
        if (it == mVolumes.end())
        {
            return;
        }
        VolumeEntry& e = it->second;
        if (!eligible(v))
        {
            noteIneligible(v, "ineligible");
            mDoomed.push_back(v); // dropped after the drain: the journal still holds this entry
            return;
        }
        if (pending(v->mDrawable.get()))
        {
            // The drawable has not finished its rebuild: its transform, volume and faces are not final. Nothing is
            // written; noteGeometryBuilt marks the volume again when the rebuild completes (F2).
            e.settleBits |= (bits & ~kDirtyFace) | ((bits & kDirtyFace) ? kDirtyLook : 0u);
            return;
        }
        syncFaceCount(rt, e, std::size_t(v->getVolume()->getNumVolumeFaces()));
        if (bits & kDirtyPlacement)
        {
            updatePlacement(rt, e);
        }
        if (bits & kDirtyLook)
        {
            updateLooks(rt, e);
        }
        else if (bits & kDirtyFace)
        {
            for (const std::uint32_t f : e.faceDirty)
            {
                updateFaceLook(rt, e, f);
            }
            e.faceDirty.clear();
        }
    }

    MeshWork mesh(Runtime& rt, Volume v)
    {
        MeshWork work;
        auto it = mVolumes.find(v);
        if (it == mVolumes.end())
        {
            return work;
        }
        VolumeEntry& e = it->second;
        if (!eligible(v))
        {
            noteIneligible(v, "ineligible");
            mDoomed.push_back(v);
            return work;
        }
        if (pending(v->mDrawable.get()))
        {
            e.settleBits |= kDirtyMesh;
            work.result = MeshWork::Deferred;
            return work;
        }
        LLVolume* vol = const_cast<LLVolume*>(v->getVolume());
        const std::size_t n = std::size_t(vol->getNumVolumeFaces());
        syncFaceCount(rt, e, n);
        if (!e.placement)
        {
            updatePlacement(rt, e);
        }
        const bool stale = e.meshStale;
        const std::uint32_t detailBits = std::bit_cast<std::uint32_t>(vol->getDetail());
        bool refused = false, rebound = false;
        for (std::size_t f = 0; f < n; ++f)
        {
            FaceState& fs = e.faces[f];
            const S32 fi = static_cast<S32>(f);
            const LLVolumeFace& vf = vol->getVolumeFace(fi);
            if (vf.mNumVertices <= 0 || vf.mNumIndices <= 0 || (vf.mNumIndices % 3) != 0 || !vf.mPositions ||
                !vf.mNormals || !vf.mIndices)
            {
                continue; // not decoded yet: the mesh arrival raises a rebuild
            }
            if (vf.mNumVertices > 65535)
            {
                if (!fs.invalid)
                {
                    fs.invalid = true; // counted once per face; 5A lifts no vertex limit
                    mCounters.bump(Counter::volumeIneligible);
                    blame(v, "over 65535 vertices");
                }
                continue;
            }
            const Fingerprint print{vol, vf.mPositions, vf.mIndices, vf.mNumVertices, vf.mNumIndices, detailBits};
            const bool sameContent = fs.keyValid && !stale && print == fs.print;
            if (sameContent && fs.invalid)
            {
                continue; // refused before and unchanged: counted then, not tried again
            }
            if (sameContent && fs.slot.slice && rt.store().find(fs.slot.slice))
            {
                continue;
            }
            bool built = false;
            const std::span<const std::uint16_t> indices(vf.mIndices, std::size_t(vf.mNumIndices));
            if (!sameContent)
            {
                // The key is the content: positions, normals, tangents, uvs and indices, all of them (A1).
                if (!buildSource(vf, mPositions, mShading))
                {
                    continue;
                }
                built = true;
                fs.invalid = false; // new content gets its own verdict
                fs.key = render::scene::contentKey({mPositions, mShading, indices, detailBits}, static_cast<Index>(f));
                fs.print = print;
                fs.keyValid = true;
            }
            const Schema schema{2u, false, false};
            Source src{};
            const auto makeSource = [&]() -> Source
            {
                if (!built)
                {
                    built = buildSource(vf, mPositions, mShading);
                }
                src = Source{mPositions, mShading, {}, indices, {}, {}};
                return src;
            };
            const auto upload = [&](const Slice& slice, const PageBuffers& gpu)
            {
                llgeometry::gl46::writeSlice(slice, gpu, src);
                return true;
            };
            const render::scene::BindResult r = render::scene::acquireFace(rt.store(), fs.slot, fs.key, schema, Index(vf.mNumVertices),
                                                           Index(vf.mNumIndices), rt.lastUseSerial(), makeSource, upload);
            work.bytes += r.bytes;
            switch (r.result)
            {
            case render::scene::Bind::Rebound:
                publishBinding(e, fs);
                rebound = true;
                break;
            case render::scene::Bind::Refused:
                refused = true; // full or failed: retried on a later frame, behind the others
                blame(v, "store refused");
                break;
            case render::scene::Bind::Invalid:
                fs.invalid = true;
                blame(v, render::mesh::invalidReasonName(r.reason));
                break;
            case render::scene::Bind::Unchanged:
                break;
            }
        }
        e.meshStale = false; // every face was hashed again in this visit; a refused one keeps its key for the retry
        if (rebound)
        {
            refreshBounds(e, true); // an edit of a fixed caster changes its extents
        }
        work.result = refused ? MeshWork::Full : MeshWork::Done; // parked by the journal until the store frees room or the content changes
        return work;
    }

    void touchFace(VolumeEntry& e, std::uint32_t f)
    {
        if (std::find(e.faceDirty.begin(), e.faceDirty.end(), f) == e.faceDirty.end())
        {
            if (e.faceDirty.size() >= 8)
            {
                mJournal.mark(e.volume, kDirtyLook); // many faces move: rebuild them together
                return;
            }
            e.faceDirty.push_back(f);
        }
        ++mMarks[std::size_t(Hook::FaceAnimated)];
        mJournal.mark(e.volume, kDirtyFace);
    }

public:
    Scene() { mCounters.setSink(&announceCounter, nullptr); }

    void touch(Volume v, std::uint32_t bits, Hook hook)
    {
        if (!v)
        {
            return;
        }
        auto it = mVolumes.find(v);
        if (it == mVolumes.end())
        {
            if (!eligible(v))
            {
                noteIneligible(v, "ineligible"); // counted once; a rigged attachment is touched every frame
                return;
            }
            mIneligible.erase(v);
            VolumeEntry e;
            e.volume = v;
            e.serial = mNextSerial++;
            it = mVolumes.emplace(v, std::move(e)).first;
            bits = kAllBits;
        }
        if (bits & kDirtyMesh)
        {
            it->second.meshStale = true;
        }
        ++mMarks[std::size_t(hook)];
        mJournal.mark(v, bits);
    }

    void touchDrawable(LLDrawable* d, std::uint32_t bits, Hook hook)
    {
        if (d && !d->isDead())
        {
            if (LLVOVolume* v = d->getVOVolume())
            {
                touch(v, bits, hook);
            }
        }
    }

    // The children of a moving root follow it: their render matrix is the parent's world matrix (F3).
    void touchLinkset(LLViewerObject* object, int depth)
    {
        if (!object || depth > 8)
        {
            return;
        }
        for (const auto& child : object->getChildren())
        {
            if (child && child->mDrawable.notNull())
            {
                touchDrawable(child->mDrawable.get(), kDirtyPlacement, Hook::Linkset);
            }
            touchLinkset(child.get(), depth + 1);
        }
    }

    void moved(LLDrawable* d)
    {
        if (!d || d->isDead())
        {
            return;
        }
        touchDrawable(d, kDirtyPlacement, Hook::Moved);
        touchLinkset(d->getVObj(), 0);
    }

    void geometryBuilt(LLDrawable* d)
    {
        LLVOVolume* v = d ? d->getVOVolume() : nullptr;
        auto it = v ? mVolumes.find(v) : mVolumes.end();
        if (it != mVolumes.end() && it->second.settleBits)
        {
            const std::uint32_t bits = it->second.settleBits;
            it->second.settleBits = 0;
            touch(v, bits, Hook::GeometryBuilt);
        }
        else if (v && it == mVolumes.end())
        {
            touch(v, kAllBits, Hook::GeometryBuilt);
        }
    }

    void faceDirty(const LLFace* face, bool animatedOnly)
    {
        const LLViewerObject* obj = face->getViewerObject();
        if (!obj || obj->getPCode() != LL_PCODE_VOLUME)
        {
            return;
        }
        const auto* v = static_cast<const LLVOVolume*>(obj);
        auto it = mVolumes.find(v);
        if (animatedOnly && it != mVolumes.end())
        {
            touchFace(it->second, static_cast<std::uint32_t>(face->getTEOffset()));
        }
        else
        {
            touch(v, kDirtyLook, Hook::FaceDirty);
        }
    }

    void forget(Volume v)
    {
        Runtime* rt = llgeometry::meshRuntimeForBookkeeping();
        mIneligible.erase(v);
        drop(rt && rt->opened() ? rt : nullptr, v, true);
    }

    void forgetFromAnyThread(Volume v)
    {
        std::lock_guard lock(mOffThreadLock);
        mOffThreadDead.push_back(v);
    }

    void shift()
    {
        // Only agent-space rows depend on the origin: their history is rejected (B/B) and they are written again.
        for (auto& [v, e] : mVolumes)
        {
            if (e.tracker.hasRow() && (e.tracker.row().meta.w & kPlacementAgentSpace))
            {
                ++e.epoch;
                ++mMarks[std::size_t(Hook::Shift)];
                mJournal.mark(v, kDirtyPlacement);
            }
        }
    }

    void resolveGltf(const LLUUID& id)
    {
        mGltfIds.forEach(id, [&](Volume v) { ++mMarks[std::size_t(Hook::Gltf)]; mJournal.mark(v, kDirtyLook); });
    }

    void resolveGltf(const LLGLTFMaterial* material)
    {
        mGltfPtrs.forEach(material, [&](Volume v) { ++mMarks[std::size_t(Hook::Gltf)]; mJournal.mark(v, kDirtyLook); });
    }

    void clear()
    {
        Runtime* rt = llgeometry::meshRuntimeForBookkeeping();
        if (rt && !rt->opened())
        {
            rt = nullptr;
        }
        for (auto& [v, e] : mVolumes)
        {
            retire(rt, e, false);
        }
        mVolumes.clear();
        mIneligible.clear();
        mHot.clear();
        mPlacementOwner.clear();
        mLookOwner.clear();
        mDoomed.clear();
        mBindings = BindingTable{};
        std::lock_guard lock(mOffThreadLock);
        mOffThreadDead.clear();
    }

    void scanWorld()
    {
        for (S32 i = 0; i < gObjectList.getNumObjects(); ++i)
        {
            LLViewerObject* obj = gObjectList.getObject(i);
            if (obj && obj->getPCode() == LL_PCODE_VOLUME && obj->mDrawable.notNull())
            {
                touch(static_cast<LLVOVolume*>(obj), kAllBits, Hook::Scan);
            }
        }
    }

    bool openFailed() const noexcept { return mOpenFailed; }
    void setOpenFailed(bool failed) noexcept { mOpenFailed = failed; }

    void publish(Runtime& rt)
    {
        ++mDisplay;
        std::vector<Volume> dead;
        {
            std::lock_guard lock(mOffThreadLock);
            dead.swap(mOffThreadDead);
        }
        for (const Volume v : dead)
        {
            mIneligible.erase(v);
            drop(&rt, v, true);
        }
        mJournal.drain(
            DrainBudget{8, 4ull << 20, 512, rt.store().freeGeneration()}, [&](Volume v, std::uint32_t bits) { rows(rt, v, bits); }, [&](Volume v) { return mesh(rt, v); });
        for (const Volume v : mDoomed)
        {
            drop(&rt, v, true);
        }
        mDoomed.clear();
        const PublishStats pub = rt.publishRows(
            [&](Index slab, Index row, PlacementRecord& out)
            {
                const auto it = mPlacementOwner.find((std::uint64_t(slab) << 32) | row);
                if (it != mPlacementOwner.end())
                {
                    out = it->second->tracker.row();
                }
            },
            [&](Index slab, Index row, LookRecord& out)
            {
                const auto it = mLookOwner.find((std::uint64_t(slab) << 32) | row);
                if (it != mLookOwner.end() && it->second.face < it->second.entry->faces.size())
                {
                    out = it->second.entry->faces[it->second.face].lookRec;
                }
            });
        mRowsPublished += pub.rows;
        mRowsCarried += pub.carried;
        report(rt);
    }

    // A5: every refusal, reserve use, carry-over and fallback is a named counter. Every five seconds in which one
    // changed, the values go to the log with the first volume that raised one.
    void report(Runtime& rt)
    {
        const double now = LLTimer::getTotalSeconds();
        if (now - mLastReport < 5.0)
        {
            return;
        }
        mLastReport = now;
        const std::uint64_t total = mCounters.total() + rt.counters().total() + mPlacementsDirtied + mLooksDirtied;
        if (total == mReportedTotal)
        {
            return;
        }
        mReportedTotal = total;
        std::string line;
        const auto add = [&](const Counters& c)
        {
            for (std::size_t i = 0; i < kCounterCount; ++i)
            {
                const auto counter = static_cast<Counter>(i);
                if (c[counter])
                {
                    line += std::string(" ") + counterName(counter) + "=" + std::to_string(c[counter]);
                }
            }
        };
        add(mCounters);
        add(rt.counters());
        std::string marks;
        for (std::size_t i = 0; i < mMarks.size(); ++i)
        {
            if (mMarks[i])
            {
                marks += std::string(" ") + kHookNames[i] + "=" + std::to_string(mMarks[i]);
            }
        }
        // The volumes that dirtied the most rows in this window: moving prims and texture animation are real, anything
        // else standing still is a false positive to find.
        std::string hot;
        std::vector<std::pair<std::uint32_t, Volume>> top;
        for (const auto& [v, n] : mHot)
        {
            top.emplace_back(n, v);
        }
        const std::size_t keep = std::min<std::size_t>(3, top.size());
        std::partial_sort(top.begin(), top.begin() + keep, top.end(),
                          [](const auto& a, const auto& b) { return a.first > b.first; });
        for (std::size_t i = 0; i < keep; ++i)
        {
            const Volume v = top[i].second;
            const bool active = v->mDrawable.notNull() && v->mDrawable->isActive();
            hot += " " + v->getID().asString() + " x" + std::to_string(top[i].first) + (active ? " active" : " static") +
                   (v->isAttachment() ? " attached" : "");
        }
        mHot.clear();
        const Stats s = stats(&rt);
        LL_INFOS("MeshStore") << "mesh store marks:" << marks << " | rows dirtied: placement " << mPlacementsDirtied << " look "
                              << mLooksDirtied << " | ineligible volumes " << mIneligibleVolumes << " | hottest in window:" << hot
                              << LL_ENDL;
        LL_INFOS("MeshStore") << "mesh store:" << line << " | volumes " << s.volumes << " faces " << s.faces << " ready "
                              << s.readyFaces << " slices " << s.slices << " refs " << s.references << " rows published "
                              << s.rowsPublished << " carried " << s.rowsCarried
                              << (mOffenderWhy ? std::string(" | first: ") + mOffender.asString() + " " + mOffenderWhy : std::string())
                              << LL_ENDL;
    }

    bool ready(const LLFace* face, Runtime& rt)
    {
        const LLViewerObject* obj = face ? face->getViewerObject() : nullptr;
        if (!obj || obj->getPCode() != LL_PCODE_VOLUME)
        {
            return false;
        }
        const auto it = mVolumes.find(static_cast<const LLVOVolume*>(obj));
        const std::size_t f = static_cast<std::size_t>(face->getTEOffset());
        if (it == mVolumes.end() || f >= it->second.faces.size())
        {
            return false;
        }
        const bool ok = mBindings.ready(it->second.faces[f].binding, rt.store(), rt.placements(), rt.looks());
        if (!ok)
        {
            mCounters.bump(Counter::bindingNotReady);
        }
        return ok;
    }

    Stats stats(Runtime* rt)
    {
        Stats out;
        out.volumes = mVolumes.size();
        out.rowsPublished = mRowsPublished;
        out.rowsCarried = mRowsCarried;
        if (rt && rt->opened())
        {
            const auto s = rt->store().stats();
            out.slices = s.live;
            out.references = s.references;
            for (auto& [v, e] : mVolumes)
            {
                for (const FaceState& fs : e.faces)
                {
                    if (fs.binding)
                    {
                        ++out.faces;
                        out.readyFaces += mBindings.ready(fs.binding, rt->store(), rt->placements(), rt->looks()) ? 1 : 0;
                    }
                }
            }
        }
        return out;
    }

#ifdef VKSTORM_MESH_SWEEP
    // Feature and diagnostic builds: read every published row and slice back from the device and compare it with
    // a record built afresh from the live viewer state (never with the owners' copies). Rows that are dirty again
    // are skipped: the device keeps their last complete content until the next copy. Logs one summary line and the
    // first offender of each kind.
    void sweep(Runtime& rt)
    {
        std::uint64_t faces = 0, ready = 0, notReady = 0, pendingVolumes = 0;
        std::uint64_t badPlacement = 0, badLook = 0, badSlice = 0;
        std::string first;
        std::size_t logged = 0;
        const auto note = [&](const char* kind, Volume v, std::size_t f, const std::string& detail)
        {
            if (first.empty())
            {
                first = std::string(kind) + " volume " + v->getID().asString() + " face " + std::to_string(f);
            }
            if (logged < 20) // every mismatch up to 20, with what differs
            {
                ++logged;
                LL_INFOS("MeshStore") << "mesh store sweep mismatch: " << kind << " volume " << v->getID().asString() << " face " << f
                                      << (v->mDrawable.notNull() && v->mDrawable->isActive() ? " active" : " static")
                                      << (v->isAttachment() ? " attached" : "") << ": " << detail << LL_ENDL;
            }
        };
        std::uint64_t notReadyNoSlice = 0, notReadyInvalid = 0, notReadyRows = 0;
        std::vector<float> positions, shading, wantPositions, wantShading;
        std::vector<std::uint16_t> indices;
        for (auto& [v, e] : mVolumes)
        {
            if (!eligible(v) || pending(v->mDrawable.get()))
            {
                ++pendingVolumes;
                continue;
            }
            LLVolume* vol = const_cast<LLVolume*>(v->getVolume());
            const std::size_t count = std::min<std::size_t>({e.faces.size(), std::size_t(v->mDrawable->getNumFaces()),
                                                             std::size_t(v->getNumTEs()), std::size_t(vol->getNumVolumeFaces())});
            const std::vector<std::uint8_t> ranks = computeRanks(v, count);

            if (e.placement && !rt.placements().dirty(e.placement))
            {
                PlacementInput in;
                PlacementRecord got{};
                if (computePlacement(v, e.serial, in))
                {
                    PlacementTracker expect;
                    expect.update(in, 0, e.epoch);
                    const PlacementRecord& want = expect.row();
                    const bool read = rt.readPlacement(e.placement, got);
                    std::string why;
                    if (!read)
                    {
                        why = "read-back failed";
                    }
                    else
                    {
                        const auto cmp = [&](const char* name, const void* a, const void* b, std::size_t bytes)
                        {
                            if (why.empty() && std::memcmp(a, b, bytes) != 0)
                            {
                                const float* fa = static_cast<const float*>(a);
                                const float* fb = static_cast<const float*>(b);
                                std::size_t k = 0;
                                while (k + 1 < bytes / 4 && std::memcmp(fa + k, fb + k, 4) == 0) ++k;
                                why = std::string(name) + "[" + std::to_string(k) + "] device " + std::to_string(fa[k]) + " wanted " + std::to_string(fb[k]);
                            }
                        };
                        cmp("model", got.model, want.model, sizeof(want.model));
                        cmp("direction", got.direction, want.direction, sizeof(want.direction));
                        cmp("scale", &got.scale, &want.scale, sizeof(want.scale));
                        if (why.empty() && got.meta.z != want.meta.z) why = "serial";
                        const std::uint32_t gf = got.meta.w & ~std::uint32_t(kPlacementHasHistory);
                        const std::uint32_t wf = want.meta.w & ~std::uint32_t(kPlacementHasHistory);
                        if (why.empty() && gf != wf)
                        {
                            why = "flags device " + std::to_string(gf) + " wanted " + std::to_string(wf);
                        }
                    }
                    if (!why.empty())
                    {
                        ++badPlacement;
                        note("placement", v, 0, why);
                    }
                }
            }

            for (std::size_t f = 0; f < e.faces.size(); ++f)
            {
                FaceState& fs = e.faces[f];
                if (!fs.binding)
                {
                    continue;
                }
                ++faces;
                if (!mBindings.ready(fs.binding, rt.store(), rt.placements(), rt.looks()))
                {
                    ++notReady;
                    if (!fs.slot.slice)
                    {
                        ++(fs.invalid ? notReadyInvalid : notReadyNoSlice);
                    }
                    else
                    {
                        ++notReadyRows;
                    }
                    note("notReady", v, f, !fs.slot.slice ? (fs.invalid ? "no slice: content refused by the store" : "no slice: not uploaded yet or refused as full")
                                                         : "slice present, a row or the slice is not copied yet");
                    continue;
                }
                ++ready;
                if (f < count && !rt.looks().dirty(fs.look))
                {
                    const LLFace* facep = v->mDrawable->getFace(static_cast<S32>(f));
                    const LLTextureEntry* tep = v->getTE(static_cast<S32>(f));
                    LookRecord got{};
                    if (facep && tep &&
                        (!rt.readLook(fs.look, got) || !(got == computeLook(v, e.serial, static_cast<S32>(f), facep, tep, ranks[f]))))
                    {
                        ++badLook;
                        note("look", v, f, "look row differs from a fresh one");
                    }
                }
                const auto slice = rt.store().find(fs.slot.slice);
                if (slice && S32(f) < vol->getNumVolumeFaces())
                {
                    const LLVolumeFace& vf = vol->getVolumeFace(static_cast<S32>(f));
                    if (vf.mNumVertices != S32(slice->vertices) || vf.mNumIndices != S32(slice->indices))
                    {
                        ++badSlice;
                        note("slice", v, f, "counts: slice " + std::to_string(slice->vertices) + "v/" + std::to_string(slice->indices) +
                                                "i, volume " + std::to_string(vf.mNumVertices) + "v/" + std::to_string(vf.mNumIndices) + "i");
                    }
                    else if (buildSource(vf, wantPositions, wantShading) && rt.readSlice(*slice, positions, shading, indices))
                    {
                        std::string why;
                        const auto firstDiff = [](const std::vector<float>& a, const std::vector<float>& b, std::size_t stride)
                        {
                            const std::size_t n = std::min(a.size(), b.size());
                            for (std::size_t k = 0; k < n; ++k)
                            {
                                if (std::memcmp(&a[k], &b[k], 4) != 0)
                                {
                                    return "vertex " + std::to_string(k / stride) + " lane " + std::to_string(k % stride) + " device " +
                                           std::to_string(a[k]) + " wanted " + std::to_string(b[k]);
                                }
                            }
                            return std::string("size ") + std::to_string(a.size()) + " vs " + std::to_string(b.size());
                        };
                        if (positions.size() != wantPositions.size() || std::memcmp(positions.data(), wantPositions.data(), positions.size() * 4) != 0)
                        {
                            why = "positions " + firstDiff(positions, wantPositions, 4);
                        }
                        else if (shading.size() != wantShading.size() || std::memcmp(shading.data(), wantShading.data(), shading.size() * 4) != 0)
                        {
                            why = "shading (normal 0-3, tangent 4-7, uv 8-11) " + firstDiff(shading, wantShading, 12);
                        }
                        else if (indices.size() != std::size_t(vf.mNumIndices) ||
                                 std::memcmp(indices.data(), vf.mIndices, indices.size() * 2) != 0)
                        {
                            std::size_t k = 0;
                            while (k < indices.size() && k < std::size_t(vf.mNumIndices) && indices[k] == vf.mIndices[k]) ++k;
                            why = "indices at " + std::to_string(k);
                        }
                        if (!why.empty())
                        {
                            ++badSlice;
                            note("slice", v, f, why);
                        }
                    }
                }
            }
        }
        LL_INFOS("MeshStore") << "mesh store sweep: volumes " << mVolumes.size() << " (still rebuilding " << pendingVolumes
                              << ") faces " << faces << " ready " << ready << " notReady " << notReady << " badPlacement "
                              << badPlacement << " badLook " << badLook << " badSlice " << badSlice
                              << (first.empty() ? std::string() : " first: " + first) << " | notReady: no slice (refused) " << notReadyInvalid
                              << ", no slice (other) " << notReadyNoSlice << ", rows pending " << notReadyRows << LL_ENDL;
    }
#endif
};

// Never destroyed: a hook that runs during exit finds a live object.
Scene& theScene() noexcept
{
    static Scene* instance = new Scene;
    return instance[0];
}

bool onMain() noexcept { return on_main_thread(); }
} // namespace

void reset() noexcept
{
    if (sActive.load() && onMain())
    {
        theScene().clear();
    }
    sActive.store(false);
    theScene().setOpenFailed(false);
}

void noteRebuildActive(LLDrawable* drawable, std::uint32_t flags) noexcept
{
    if (!onMain())
    {
        return;
    }
    std::uint32_t bits = 0;
    if (flags & LLDrawable::REBUILD_VOLUME) bits |= kAllBits;
    if (flags & LLDrawable::REBUILD_POSITION) bits |= kDirtyPlacement; // the volume's faces do not change with a position
    if (flags & (LLDrawable::REBUILD_TCOORD | LLDrawable::REBUILD_COLOR)) bits |= kDirtyLook;
    if (bits)
    {
        theScene().touchDrawable(drawable, bits, Hook::Rebuild);
    }
}

void noteMovedActive(LLDrawable* drawable) noexcept
{
    if (onMain())
    {
        theScene().moved(drawable);
    }
}

void noteTexturedActive(LLDrawable* drawable) noexcept
{
    if (onMain())
    {
        theScene().touchDrawable(drawable, kDirtyLook, Hook::Textured);
    }
}

void noteGeometryBuiltActive(LLDrawable* drawable) noexcept
{
    if (onMain())
    {
        theScene().geometryBuilt(drawable);
    }
}

void noteAgentShiftActive() noexcept
{
    if (onMain())
    {
        theScene().shift();
    }
}

void unregisterVolumeActive(LLVOVolume* volume) noexcept
{
    if (onMain())
    {
        theScene().forget(volume);
    }
    else
    {
        theScene().forgetFromAnyThread(volume); // applied at the next publication, which never dereferences it
    }
}

void notifyFaceDirtyActive(LLFace* face) noexcept
{
    if (face && onMain())
    {
        theScene().faceDirty(face, false);
    }
}

void notifyFaceAnimatedActive(LLFace* face) noexcept
{
    if (face && onMain())
    {
        theScene().faceDirty(face, true);
    }
}

void notifyGltfBaseResolvedActive(const LLUUID& materialAssetId) noexcept
{
    if (onMain())
    {
        theScene().resolveGltf(materialAssetId);
    }
}

void notifyGltfMaterialInstanceChangedActive(const LLGLTFMaterial* material) noexcept
{
    if (onMain())
    {
        theScene().resolveGltf(material);
    }
}

void prepareDisplay() noexcept
{
    static LLCachedControl<bool> setting(gSavedSettings, "RenderMeshStoreJournal", false);
    const bool enabled = setting;
    Scene& s = theScene();
    if (!enabled)
    {
        if (sActive.load())
        {
            s.clear();
            sActive.store(false);
            // Give the device memory back: the staging rings, the slabs and the pages.
            if (auto* rt = llgeometry::meshRuntime())
            {
                rt->close();
            }
        }
        s.setOpenFailed(false);
        return;
    }
    if (!onMain() || s.openFailed())
    {
        return;
    }
    Runtime* rt = llgeometry::meshRuntime(); // null in a snapshot or on a device the store does not support
    if (!rt)
    {
        return;
    }
    if (!rt->open())
    {
        s.setOpenFailed(true); // not retried until the setting is switched off and on again
        LL_WARNS_ONCE("MeshStore") << "the mesh store could not open its device storage; the journal stays idle" << LL_ENDL;
        return;
    }
    rt->counters().setSink(&announceCounter, nullptr);
    if (!sActive.load())
    {
        sActive.store(true);
        s.scanWorld();
    }
    s.publish(*rt);
#ifdef VKSTORM_MESH_SWEEP
    if (!gSavedSettings.controlExists("RenderMeshStoreSweep"))
    {
        gSavedSettings.declareBOOL("RenderMeshStoreSweep", false,
                                   "Mesh store world sweep (diagnostic builds only): compare every published row and slice with a fresh build, once.",
                                   LLControlVariable::PERSIST_NO);
    }
    if (gSavedSettings.getBOOL("RenderMeshStoreSweep"))
    {
        gSavedSettings.setBOOL("RenderMeshStoreSweep", false);
        s.sweep(*rt);
    }
#endif
}

bool faceReady(const LLFace* face) noexcept
{
    Runtime* rt = llgeometry::meshRuntimeForBookkeeping();
    return sActive.load() && onMain() && rt && rt->opened() && theScene().ready(face, *rt);
}

Stats stats() noexcept
{
    return theScene().stats(llgeometry::meshRuntimeForBookkeeping());
}
} // namespace llmeshscene
#endif
