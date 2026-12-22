// SPDX-License-Identifier: GPL-3.0-or-later
#include "llviewerprecompiledheaders.h"

#include "llmeshscene.h"
#include "llgeometryplatform.h"

#if !LL_HAS_GL46_DEVICE
namespace llmeshscene
{
void reset() noexcept {}
void noteRebuild(LLDrawable*, std::uint32_t) noexcept {}
void noteMoved(LLDrawable*) noexcept {}
void noteTextured(LLDrawable*) noexcept {}
void noteAgentShift(const LLVector3&) noexcept {}
void unregisterVolume(LLVOVolume*) noexcept {}
void notifyFaceDirty(LLFace*) noexcept {}
void notifyFaceMediaChanged(LLFace*) noexcept {}
void notifyGltfBaseResolved(const LLUUID&) noexcept {}
void notifyGltfMaterialInstanceChanged(const LLGLTFMaterial*) noexcept {}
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
#include "llprojectorshadowpool.h"
#include "llshadowdirtyfeed.h"
#include "llstochasticlayerrank.h"
#include "llstochasticstate.h"
#include "lltextureentry.h"
#include "llthread.h"
#include "llviewercontrol.h"
#include "llviewerobjectlist.h"
#include "llvolume.h"
#include "llvovolume.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <optional>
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

// Padding-free streaming digest of a shape (two 64-bit lanes).
struct Hasher128
{
    std::uint64_t h1, h2;
    explicit constexpr Hasher128(std::uint64_t seed) noexcept
        : h1(0xcbf29ce484222325ull ^ seed), h2(0x84222325cbf29ce4ull ^ (seed * 0x9e3779b97f4a7c15ull))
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
        const float clean = (v == 0.f) ? 0.f : v; // -0 and +0 are one value
        std::uint32_t bits = 0;
        std::memcpy(&bits, &clean, sizeof(bits));
        addBytes(&bits, sizeof(bits));
    }
    template<class T>
    void addScalar(const T& v) noexcept
    {
        addBytes(&v, sizeof(v));
    }
    AssetId finish() const noexcept
    {
        const auto mix = [](std::uint64_t z) noexcept
        {
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
            return z ^ (z >> 31);
        };
        const std::uint64_t f1 = mix(h1), f2 = mix(h2);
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

// Each counter is announced once, at its first increment.
void announceCounter(void*, Counter counter, std::uint64_t) noexcept
{
    switch (counter)
    {
#define X(name)                                                                                   \
    case Counter::name:                                                                           \
    {                                                                                             \
        LL_WARNS_ONCE("MeshStore") << "mesh store counter " #name " was raised" << LL_ENDL;      \
        break;                                                                                    \
    }
        RENDER_MESH_COUNTERS(X)
#undef X
    default:
        break;
    }
}

struct FaceState
{
    Handle slice{};
    Key key{};
    Schema schema{};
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
    std::optional<llprojectorpool::Aabb> bounds;
    std::vector<FaceState> faces;
};

struct LookOwner
{
    VolumeEntry* entry{};
    std::uint32_t face{};
};

class Scene final
{
public:
    bool active{false};
    std::uint32_t display{0};

private:
    Counters mCounters;
    Journal<Volume> mJournal{mCounters};
    SubscriberIndex<LLUUID, Volume> mGltfIds;
    SubscriberIndex<const LLGLTFMaterial*, Volume> mGltfPtrs;
    BindingTable mBindings;
    std::unordered_map<Volume, VolumeEntry> mVolumes;
    std::unordered_map<std::uint64_t, VolumeEntry*> mPlacementOwner;
    std::unordered_map<std::uint64_t, LookOwner> mLookOwner;
    std::uint32_t mNextSerial{1};
    std::uint64_t mRowsPublished{};
    std::uint64_t mRowsCarried{};
    std::vector<float> mPositions, mShading;
    std::vector<Volume> mDoomed;

    // ---- eligibility ----

    // A volume the store takes in 5A: loaded, a drawable, not rigged and not flexible.
    static bool eligible(const LLVOVolume* v) noexcept
    {
        return v && !v->isDead() && v->mDrawable.notNull() && !v->mDrawable->isDead() && v->getVolume() &&
               !v->isRiggedMesh() && !v->isFlexible();
    }

    // ---- key and source ----

    static Key buildKey(const LLVOVolume* v, S32 faceIdx, const LLVolumeFace& vf) noexcept
    {
        const LLVolume* vol = v->getVolume();
        Key key{};
        key.lod = static_cast<Index>(std::max<S32>(0, v->getLOD()));
        key.face = static_cast<Index>(faceIdx);
        Hasher128 h(v->isMesh() ? 0x4d455348ull : (v->isSculpted() ? 0x5c0197ull : 0x921d54a9eull));
        const LLVolumeParams& vp = vol->getParams();
        if (v->isMesh() || v->isSculpted())
        {
            h.addBytes(vp.getSculptID().mData, 16);
            h.addScalar(vp.getSculptType());
            h.addScalar(std::int32_t(vol->getSculptLevel()));
        }
        else
        {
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
        }
        h.addScalar(std::int32_t(vf.mNumVertices));
        h.addScalar(std::int32_t(vf.mNumIndices));
        // A guard on the decoded content itself: sixteen vertices and eight indices spread over the face.
        for (int s = 0; s < 16; ++s)
        {
            const S32 i = static_cast<S32>((std::int64_t(vf.mNumVertices - 1) * s) / 15);
            const float* p = vf.mPositions[i].getF32ptr();
            h.addFloat(p[0]);
            h.addFloat(p[1]);
            h.addFloat(p[2]);
        }
        for (int s = 0; s < 8; ++s)
        {
            h.addScalar(vf.mIndices[(std::int64_t(vf.mNumIndices - 1) * s) / 7]);
        }
        key.asset = h.finish();
        return key;
    }

    // Static faces only in 5A: positions (xyz, 1), shading (normal4, tangent4, uv4).
    void buildSource(const LLVolumeFace& vf)
    {
        const std::size_t n = static_cast<std::size_t>(vf.mNumVertices);
        mPositions.resize(n * 4u);
        mShading.resize(n * 12u);
        for (std::size_t i = 0; i < n; ++i)
        {
            const float* pp = vf.mPositions[i].getF32ptr();
            const float* nn = vf.mNormals[i].getF32ptr();
            const float* tt = vf.mTangents[i].getF32ptr();
            float* p = &mPositions[4 * i];
            float* s = &mShading[12 * i];
            p[0] = pp[0]; p[1] = pp[1]; p[2] = pp[2]; p[3] = 1.0f;
            s[0] = nn[0]; s[1] = nn[1]; s[2] = nn[2]; s[3] = 0.0f;
            s[4] = tt[0]; s[5] = tt[1]; s[6] = tt[2]; s[7] = tt[3];
            s[8] = vf.mTexCoords ? vf.mTexCoords[i].mV[0] : 0.0f;
            s[9] = vf.mTexCoords ? vf.mTexCoords[i].mV[1] : 0.0f;
            s[10] = 0.0f;
            s[11] = 0.0f;
        }
    }

    // ---- bindings and rows ----

    void bindingOf(FaceState& fs, const Binding& b)
    {
        if (!fs.binding)
        {
            fs.binding = mBindings.add(b);
        }
        else if (Binding* cur = mBindings.get(fs.binding))
        {
            *cur = b;
        }
    }

    void publishBinding(const VolumeEntry& e, FaceState& fs)
    {
        bindingOf(fs, Binding{fs.slice, e.placement, fs.look});
    }

    void releaseFace(Runtime& rt, VolumeEntry& e, FaceState& fs)
    {
        const Serial last = rt.lastUseSerial();
        if (fs.slice)
        {
            rt.store().release(fs.slice, last);
        }
        if (fs.look)
        {
            mLookOwner.erase(rowKey(fs.look));
            rt.looks().release(fs.look, last);
        }
        if (fs.binding)
        {
            mBindings.remove(fs.binding);
        }
        fs = FaceState{};
        (void)e;
    }

    void syncFaceCount(Runtime& rt, VolumeEntry& e, std::size_t count)
    {
        while (e.faces.size() > count)
        {
            releaseFace(rt, e, e.faces.back());
            e.faces.pop_back();
        }
        e.faces.resize(count);
    }

    void retire(Runtime* rt, VolumeEntry& e)
    {
        mGltfIds.remove(e.volume);
        mGltfPtrs.remove(e.volume);
        if (e.bounds)
        {
            LLShadowDirtyFeed::pushBox(*e.bounds, llprojectorpool::Cause::Edit); // H18: the box it leaves
            e.bounds.reset();
        }
        if (rt)
        {
            for (FaceState& fs : e.faces)
            {
                releaseFace(*rt, e, fs);
            }
            if (e.placement)
            {
                mPlacementOwner.erase(rowKey(e.placement));
                rt->placements().release(e.placement, rt->lastUseSerial());
            }
        }
        else
        {
            for (FaceState& fs : e.faces)
            {
                if (fs.look) mLookOwner.erase(rowKey(fs.look));
            }
            if (e.placement) mPlacementOwner.erase(rowKey(e.placement));
        }
        mJournal.forget(e.volume);
    }

    void drop(Runtime* rt, Volume v)
    {
        auto it = mVolumes.find(v);
        if (it == mVolumes.end())
        {
            return;
        }
        retire(rt, it->second);
        for (const FaceState& fs : it->second.faces)
        {
            if (fs.binding) mBindings.remove(fs.binding); // only reached when rt is null
        }
        mVolumes.erase(it);
    }

    // ---- placement ----

    bool updatePlacement(Runtime& rt, VolumeEntry& e)
    {
        LLVOVolume* vobj = const_cast<LLVOVolume*>(e.volume);
        LLDrawable* drawable = vobj->mDrawable.get();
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

        PlacementInput in;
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
        in.objectSerial = e.serial;
        in.flags = kPlacementValid | (agentSpace ? kPlacementAgentSpace : 0u) | (drawable->isActive() ? kPlacementActive : 0u);

        const bool changed = e.tracker.update(in, display, e.epoch);

        if (!e.placement)
        {
            e.placement = rt.placements().acquire();
            if (!e.placement)
            {
                mJournal.mark(e.volume, kDirtyPlacement); // the refusal is counted; retry next frame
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
        }

        // H18: a fixed caster that moved or changed dirties the box it left as well as the box it entered.
        if (changed && !drawable->isActive() && !vobj->isAttachment() && !vobj->isAnimatedObject())
        {
            std::optional<llprojectorpool::Aabb> after;
            llprojectorpool::Aabb box{};
            if (LLShadowDirtyFeed::extentsOf(drawable, box))
            {
                after = box;
            }
            invalidateCasterBounds(e.bounds, after, true,
                [](const llprojectorpool::Aabb& b) { LLShadowDirtyFeed::pushBox(b, llprojectorpool::Cause::Mover); });
            e.bounds = after;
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

    // H21: the sibling layer ranks of the object, from the volume in ascending TE order, before any culling.
    void assignRanks(VolumeEntry& e, LLDrawable* drawable, const LLVolume* vol, std::size_t n)
    {
        std::vector<std::size_t> eligibleFaces;
        std::vector<LLStochasticLayerRank::Box> boxes;
        for (std::size_t f = 0; f < n; ++f)
        {
            const LLFace* facep = drawable->getFace(static_cast<S32>(f));
            const LLTextureEntry* tep = e.volume->getTE(static_cast<S32>(f));
            const LLVolumeFace& vf = vol->getVolumeFace(static_cast<S32>(f));
            if (facep && tep && vf.mExtents && faceEntersBlendedStochastic(facep, tep))
            {
                const float* lo = vf.mExtents[0].getF32ptr();
                const float* hi = vf.mExtents[1].getF32ptr();
                eligibleFaces.push_back(f);
                boxes.push_back({{lo[0], lo[1], lo[2]}, {hi[0], hi[1], hi[2]}});
            }
            e.faces[f].rank = 0;
        }
        if (!eligibleFaces.empty())
        {
            LLStochasticLayerRank::assign(
                eligibleFaces.size(), [&](std::size_t i) { return boxes[i]; },
                [&](std::size_t i, std::uint8_t r) { e.faces[eligibleFaces[i]].rank = r; });
        }
    }

    LookRecord buildLook(const VolumeEntry& e, S32 faceIdx, const LLFace* facep, const LLTextureEntry* tep,
                         std::uint8_t rank) const
    {
        const LLVOVolume* vobj = e.volume;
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
                      (e.serial & 0x00FFFFFFu) | (std::uint32_t(faceIdx & 0xFF) << 24)};
        return look;
    }

    void updateLooks(Runtime& rt, VolumeEntry& e)
    {
        LLVOVolume* vobj = const_cast<LLVOVolume*>(e.volume);
        LLDrawable* drawable = vobj->mDrawable.get();
        const LLVolume* vol = vobj->getVolume();
        std::vector<FaceState>& faces = e.faces;
        const std::size_t count = std::min<std::size_t>(
            {faces.size(), std::size_t(drawable->getNumFaces()), std::size_t(vobj->getNumTEs())});
        assignRanks(e, drawable, vol, count);
        refreshGltfSubscriptions(e);
        for (std::size_t f = 0; f < count; ++f)
        {
            const LLFace* facep = drawable->getFace(static_cast<S32>(f));
            const LLTextureEntry* tep = vobj->getTE(static_cast<S32>(f));
            if (!facep || !tep)
            {
                continue; // the face does not exist yet; its creation raises a rebuild, which marks the volume again
            }
            FaceState& fs = faces[f];
            const LookRecord rec = buildLook(e, static_cast<S32>(f), facep, tep, fs.rank);
            if (!fs.look)
            {
                fs.look = rt.looks().acquire();
                if (!fs.look)
                {
                    mJournal.mark(e.volume, kDirtyLook);
                    continue;
                }
                mLookOwner[rowKey(fs.look)] = {&e, static_cast<std::uint32_t>(f)};
                fs.lookRec = rec;
                publishBinding(e, fs);
            }
            else if (!(rec == fs.lookRec))
            {
                fs.lookRec = rec;
                rt.looks().markDirty(fs.look);
            }
        }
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
            mCounters.bump(Counter::volumeIneligible);
            mDoomed.push_back(v); // dropped after the drain: the journal still holds this entry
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
            mCounters.bump(Counter::volumeIneligible);
            mDoomed.push_back(v);
            return work;
        }
        LLVolume* vol = const_cast<LLVolume*>(v->getVolume());
        const std::size_t n = std::size_t(vol->getNumVolumeFaces());
        syncFaceCount(rt, e, n);
        if (!e.placement)
        {
            updatePlacement(rt, e);
        }
        bool refused = false;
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
                mCounters.bump(Counter::volumeIneligible); // 5A lifts no vertex limit
                continue;
            }
            const Key key = buildKey(v, fi, vf);
            const Schema schema{2u, false, false};
            if (fs.slice && fs.key == key && fs.schema == schema && rt.store().find(fs.slice))
            {
                continue;
            }
            // A2: acquire the new slice before releasing the old one.
            Slice next{};
            if (auto hit = rt.store().acquireExisting(key, schema))
            {
                next = *hit;
            }
            else
            {
                if (!vf.mTangents)
                {
                    vol->genTangents(fi);
                }
                if (!vf.mTangents)
                {
                    continue;
                }
                buildSource(vf);
                const Source src{mPositions, mShading, {}, std::span<const std::uint16_t>(vf.mIndices, std::size_t(vf.mNumIndices)), {}, {}};
                const Acquired a = rt.acquireSlice(key, src);
                if (!a)
                {
                    if (a.outcome != Outcome::Invalid)
                    {
                        refused = true; // full or failed: retried on a later frame, behind the others
                    }
                    continue;
                }
                next = a.slice;
                work.bytes += next.bytes();
            }
            if (fs.slice)
            {
                rt.store().release(fs.slice, rt.lastUseSerial());
            }
            fs.slice = next.handle;
            fs.key = key;
            fs.schema = schema;
            publishBinding(e, fs);
        }
        work.result = refused ? MeshWork::Refused : MeshWork::Done;
        return work;
    }

public:
    Scene() { mCounters.setSink(&announceCounter, nullptr); }

    Counters& counters() noexcept { return mCounters; }

    void touch(Volume v, std::uint32_t bits)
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
                mCounters.bump(Counter::volumeIneligible);
                return;
            }
            VolumeEntry e;
            e.volume = v;
            e.serial = mNextSerial++;
            mVolumes.emplace(v, std::move(e));
            bits = kAllBits;
        }
        mJournal.mark(v, bits);
    }

    void touchDrawable(LLDrawable* d, std::uint32_t bits)
    {
        if (d && !d->isDead())
        {
            if (LLVOVolume* v = d->getVOVolume())
            {
                touch(v, bits);
            }
        }
    }

    void forget(Volume v)
    {
        drop(llgeometry::meshRuntimeForBookkeeping(), v);
    }

    void shift()
    {
        // Only agent-space rows depend on the origin: their history is rejected (B/B) and they are written again.
        for (auto& [v, e] : mVolumes)
        {
            if (e.tracker.hasRow() && (e.tracker.row().meta.w & kPlacementAgentSpace))
            {
                ++e.epoch;
                mJournal.mark(v, kDirtyPlacement);
            }
        }
    }

    void resolveGltf(const LLUUID& id)
    {
        mGltfIds.forEach(id, [&](Volume v) { mJournal.mark(v, kDirtyLook); });
    }

    void resolveGltf(const LLGLTFMaterial* material)
    {
        mGltfPtrs.forEach(material, [&](Volume v) { mJournal.mark(v, kDirtyLook); });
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
            retire(rt, e);
        }
        mVolumes.clear();
        mPlacementOwner.clear();
        mLookOwner.clear();
        mBindings = BindingTable{};
    }

    void scanWorld()
    {
        for (S32 i = 0; i < gObjectList.getNumObjects(); ++i)
        {
            LLViewerObject* obj = gObjectList.getObject(i);
            if (obj && obj->getPCode() == LL_PCODE_VOLUME && obj->mDrawable.notNull())
            {
                touch(static_cast<LLVOVolume*>(obj), kAllBits);
            }
        }
    }

    void publish(Runtime& rt)
    {
        ++display;
        const auto drain = mJournal.drain(
            DrainBudget{}, [&](Volume v, std::uint32_t bits) { rows(rt, v, bits); }, [&](Volume v) { return mesh(rt, v); });
        const PublishStats pub = rt.publishRows(
            [&](Index slab, Index row, PlacementRecord& out)
            {
                const auto it = mPlacementOwner.find((std::uint64_t(slab) << 32) | row);
                out = it != mPlacementOwner.end() ? it->second->tracker.row() : PlacementRecord{};
            },
            [&](Index slab, Index row, LookRecord& out)
            {
                const auto it = mLookOwner.find((std::uint64_t(slab) << 32) | row);
                out = (it != mLookOwner.end() && it->second.face < it->second.entry->faces.size())
                          ? it->second.entry->faces[it->second.face].lookRec
                          : LookRecord{};
            });
        for (const Volume v : mDoomed)
        {
            drop(&rt, v);
        }
        mDoomed.clear();
        mRowsPublished += pub.rows;
        mRowsCarried += pub.carried;
        (void)drain;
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
    // Feature and diagnostic builds: read every published row and slice back from the device and compare it
    // with a fresh build of the expected record. Logs one summary line.
    void sweep(Runtime& rt)
    {
        std::uint64_t faces = 0, ready = 0, badPlacement = 0, badLook = 0, badSlice = 0, notReady = 0;
        std::vector<float> positions, shading;
        std::vector<std::uint16_t> indices;
        for (auto& [v, e] : mVolumes)
        {
            LLVolume* vol = const_cast<LLVolume*>(v->getVolume());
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
                    continue;
                }
                ++ready;
                if (!rt.placements().dirty(e.placement))
                {
                    PlacementRecord got{};
                    if (!rt.readPlacement(e.placement, got) || !(got == e.tracker.row())) ++badPlacement;
                }
                if (!rt.looks().dirty(fs.look))
                {
                    LookRecord got{};
                    if (!rt.readLook(fs.look, got) || !(got == fs.lookRec)) ++badLook;
                }
                const auto slice = rt.store().find(fs.slice);
                if (slice && vol && S32(f) < vol->getNumVolumeFaces())
                {
                    const LLVolumeFace& vf = vol->getVolumeFace(S32(f));
                    if (vf.mTangents && vf.mNumVertices == S32(slice->vertices) && rt.readSlice(*slice, positions, shading, indices))
                    {
                        buildSource(vf);
                        const bool same = positions == mPositions && shading == mShading &&
                                          indices.size() == std::size_t(vf.mNumIndices) &&
                                          std::memcmp(indices.data(), vf.mIndices, indices.size() * 2) == 0;
                        if (!same) ++badSlice;
                    }
                }
            }
        }
        LL_INFOS("MeshStore") << "mesh store sweep: volumes " << mVolumes.size() << " faces " << faces << " ready " << ready
                              << " notReady " << notReady << " badPlacement " << badPlacement << " badLook " << badLook
                              << " badSlice " << badSlice << LL_ENDL;
    }
#endif
};

Scene& scene() noexcept
{
    static Scene instance;
    return instance;
}

bool live() noexcept
{
    return scene().active && on_main_thread();
}
} // namespace

void reset() noexcept
{
    if (scene().active)
    {
        scene().clear();
    }
}

void noteRebuild(LLDrawable* drawable, std::uint32_t flags) noexcept
{
    if (!live())
    {
        return;
    }
    std::uint32_t bits = 0;
    if (flags & LLDrawable::REBUILD_VOLUME) bits |= kAllBits;
    if (flags & LLDrawable::REBUILD_POSITION) bits |= kDirtyPlacement | kDirtyMesh;
    if (flags & (LLDrawable::REBUILD_TCOORD | LLDrawable::REBUILD_COLOR)) bits |= kDirtyLook;
    if (bits)
    {
        scene().touchDrawable(drawable, bits);
    }
}

void noteMoved(LLDrawable* drawable) noexcept
{
    if (live())
    {
        scene().touchDrawable(drawable, kDirtyPlacement);
    }
}

void noteTextured(LLDrawable* drawable) noexcept
{
    if (live())
    {
        scene().touchDrawable(drawable, kDirtyLook);
    }
}

void noteAgentShift(const LLVector3&) noexcept
{
    if (live())
    {
        scene().shift();
    }
}

void unregisterVolume(LLVOVolume* volume) noexcept
{
    if (live())
    {
        scene().forget(volume);
    }
}

void notifyFaceDirty(LLFace* face) noexcept
{
    if (!live() || !face)
    {
        return;
    }
    const LLViewerObject* obj = face->getViewerObject();
    if (obj && obj->getPCode() == LL_PCODE_VOLUME)
    {
        scene().touch(static_cast<const LLVOVolume*>(obj), kDirtyLook);
    }
}

void notifyFaceMediaChanged(LLFace* face) noexcept
{
    notifyFaceDirty(face);
}

void notifyGltfBaseResolved(const LLUUID& materialAssetId) noexcept
{
    if (live())
    {
        scene().resolveGltf(materialAssetId);
    }
}

void notifyGltfMaterialInstanceChanged(const LLGLTFMaterial* material) noexcept
{
    if (live())
    {
        scene().resolveGltf(material);
    }
}

void prepareDisplay() noexcept
{
    static LLCachedControl<bool> setting(gSavedSettings, "RenderMeshStoreJournal", false);
    const bool enabled = setting;
    Scene& s = scene();
    if (!enabled)
    {
        if (s.active)
        {
            s.clear();
            s.active = false;
        }
        return;
    }
    if (!on_main_thread())
    {
        return;
    }
    Runtime* rt = llgeometry::meshRuntime(); // null in a snapshot or on a device the store does not support
    if (!rt || !rt->open())
    {
        return;
    }
    rt->counters().setSink(&announceCounter, nullptr);
    if (!s.active)
    {
        s.active = true;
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
    return live() && rt && rt->opened() && scene().ready(face, *rt);
}

Stats stats() noexcept
{
    return scene().stats(llgeometry::meshRuntimeForBookkeeping());
}
} // namespace llmeshscene
#endif
