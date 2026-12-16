// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

#pragma once

#include "llgl.h"
#include "llpointer.h"
#include "llslangbindings.h"
#include "v3math.h"
#include <glm/mat4x4.hpp>
#include <unordered_map>
#include <vector>

class LLCamera;
class LLDrawable;
class LLRenderTarget;

// Stage 3.2: Virtual Shadow Maps (VSM) physical page pool and on-demand page scheduler.
// Owns a 4096x4096 D32F physical atlas (1024 pages of 128x128), GPU page-request compute pass
// (vsmMarkPagesC.glsl), triple-buffered persistent SSBOs (bindings 4/5/6), and LRU page allocator.
// Eliminates the fixed 16-light cap and distance pop-in for shadowed point lights.
class LLVirtualShadowMaps
{
public:
    LLVirtualShadowMaps() = default;
    ~LLVirtualShadowMaps();

    LLVirtualShadowMaps(const LLVirtualShadowMaps&) = delete;
    LLVirtualShadowMaps& operator=(const LLVirtualShadowMaps&) = delete;

    // Load vsmMarkPagesC.glsl and allocate the 4096x4096 D32F page pool + persistent SSBOs.
    bool init();

    // Release all GL objects, buffers, fences, and light records.
    void release();

    bool ready() const { return mReady; }

    // True when VSM is initialized and active for the current shadow method/detail.
    bool active() const;

    // Remove a destroyed light drawable and free its virtual/physical pages.
    void forget(const LLDrawable* drawable);

    // Main-thread update called from LLPipeline::generateSunShadow():
    // 1) Reads back async GPU page requests from the prior frame (zero-stall).
    // 2) Refreshes active point-light virtual slots and invalidates moved lights / avatar-overlapping pages.
    // 3) Refreshes the scene cache and composites the current local pose into temporary faces.
    void update(LLCamera& camera);

    // Returns the VsmLightMeta base index (0..kVsmMaxViews-6) for a shadowed point light, or -1 if unshadowed.
    S32 shadowViewBaseFor(const LLDrawable* drawable) const;

    // Upload current view-space VsmLightMeta + PageTable SSBOs and bind bindings 4, 5, 6 + atlas on unit 13.
    void bindForLighting(const glm::mat4& view_mat);

    // Dispatch vsmMarkPagesC.glsl at half resolution and queue async readback of requested pages.
    void markVisiblePages(LLRenderTarget* gbuf, S32 vp_w, S32 vp_h);

    // Unbind texture unit 13 and advance the triple-buffer ring slot with a GLsync fence.
    void finishLighting();

private:
    static constexpr U32 kRingFrames        = 3;
    static constexpr U32 kFacesPerPoint     = 6;
    static constexpr U32 kPagesPerFaceAxis  = vkstorm::slang::kVsmPointPagesPerAxis; // 4 (512x512 virtual)
    static constexpr U32 kPagesPerFace      = kPagesPerFaceAxis * kPagesPerFaceAxis; // 16
    static constexpr U32 kPagesPerPoint     = kFacesPerPoint * kPagesPerFace;        // 96
    static constexpr U32 kMaxPointSlots     = vkstorm::slang::kVsmMaxViews / kFacesPerPoint; // 85 simultaneous lights
    static constexpr U32 kMaxPagesPerFrame  = 24;
    static constexpr F32 kPageBudgetMs      = 2.5f;

    // One row of complete faces, outside the LRU. The lighting table alone
    // references these pages. No local pose survives in the scene cache.
    static constexpr U32 kFaceSlots = vkstorm::slang::kVsmPoolPagesPerAxis / kPagesPerFaceAxis;
    static constexpr U32 kScenePages = vkstorm::slang::kVsmMaxPhysicalPages - kFaceSlots * kPagesPerFace;
    static_assert(vkstorm::slang::kVsmPoolPagesPerAxis % kPagesPerFaceAxis == 0 && kScenePages > 0);
    struct Overlay { U32 vp, source, destination; };
    std::vector<Overlay> mOverlays;

    struct PhysicalPage
    {
        S32 ownerVirtualPage = -1; // index into mVirtualPages, or -1 if free
        U32 lastUsedFrame    = 0;
        U8 avatarMask = 0;         // potential casters when last drawn, including departed ones
    };

    struct PointLightSlot
    {
        LLPointer<LLDrawable> drawable;
        LLVector3 originAgent;
        F32 radius            = 0.f;
        U32 slotIndex         = 0;   // 0..kMaxPointSlots-1
        U32 lastSeenFrame     = 0;
        bool valid            = false;
    };

    S32 allocatePhysicalPage(S32 virtual_page_idx, const std::vector<U8>& admitted);
    void freeLightSlot(U32 slot_idx);
    void renderVirtualPage(const PointLightSlot& slot, U32 face, U32 px, U32 py, U32 phys_idx, LLCamera& base_cam, bool pose = false);

    U32 mMarkProg        = 0;
    U32 mAtlasTex        = 0;
    U32 mFbo             = 0;

    U32 mLightMetaSSBO   = 0;
    U32 mPageTableSSBO   = 0;
    U32 mPageReqSSBO     = 0;
    U32 mReadbackBuf     = 0;

    U8* mLightMetaMapped = nullptr;
    U8* mPageTableMapped = nullptr;
    U8* mReadbackMapped  = nullptr;

    GLsizeiptr mLightMetaStride = 0;
    GLsizeiptr mPageTableStride = 0;
    GLsizeiptr mReadbackStride  = 0;

    GLsync mLightingFences[kRingFrames] = { nullptr, nullptr, nullptr };
    GLsync mReadbackFences[kRingFrames] = { nullptr, nullptr, nullptr };
    U32 mRingSlot        = 0;
    U32 mReadbackWrite   = 0;
    U32 mFrameCounter    = 1;

    std::vector<PhysicalPage> mPhysPages;
    std::vector<U32> mPageTableCpu;       // kVsmMaxVirtualPages entries (kVsmPageAllocatedBit | physIdx)
    std::vector<U8> mVirtualPageDirty;    // 1 if virtual page needs redraw
    std::vector<U32> mVirtualPageReqFrame;// last frame GPU requested this virtual page
    std::vector<U32> mPageWaitFrames; // consecutive eligible frames without service, including misses
    std::vector<PointLightSlot> mSlots;
    std::unordered_map<const LLDrawable*, U32> mDrawableToSlot;
    U32 mLastDirtyShifts = 0;

    bool mReady     = false;
    bool mAttempted = false;
};
