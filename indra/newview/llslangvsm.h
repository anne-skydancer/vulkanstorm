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

namespace vkstorm::slang
{
// Shared by the two persistent upload rings. A timeout does not release a slot.
void waitForLightingSlot(GLsync& fence);
}

class LLCamera;
class LLDrawable;
class LLRenderTarget;

// Stage 3.2: Virtual Shadow Maps (VSM) physical page pool and on-demand page scheduler.
// Owns an 8192x8192 D32F physical atlas (4096 pages of 128x128), GPU page-request compute pass
// (vsmMarkPagesC.glsl), multi-slot persistent SSBO rings (bindings 4/5/6), distance-adaptive
// virtual face resolution (256/512/1024 per cube face), and LRU static page allocator with a
// dedicated 1024-page transient dynamic-avatar overlay strip.
class LLVirtualShadowMaps
{
public:
    LLVirtualShadowMaps() = default;
    ~LLVirtualShadowMaps();

    LLVirtualShadowMaps(const LLVirtualShadowMaps&) = delete;
    LLVirtualShadowMaps& operator=(const LLVirtualShadowMaps&) = delete;

    // Load vsmMarkPagesC.glsl and allocate the 8192x8192 D32F page pool + persistent SSBOs.
    bool init();

    // Release all GL objects, buffers, fences, and light records.
    void release();

    bool ready() const { return mReady; }

    // True when VSM is initialized and active for the current shadow method/detail.
    bool active() const;

    // Remove a destroyed light drawable and free its virtual/physical pages.
    void forget(const LLDrawable* drawable);

    // Main-thread update called from LLPipeline::generateSunShadow():
    // 1) Reads back async GPU page requests from prior main-camera frames (zero-stall).
    // 2) Refreshes active point-light virtual slots with adaptive virtual resolution (2/4/8 pages/axis).
    // 3) Refreshes the static scene cache and composites current dynamic avatar poses into scratch rectangles.
    void update(LLCamera& camera);

    // Returns the VsmLightMeta base index (0..kVsmMaxViews-6) for a shadowed point light, or -1 if unshadowed.
    S32 shadowViewBaseFor(const LLDrawable* drawable) const;

    // Upload current view-space VsmLightMeta + PageTable SSBOs and bind bindings 4, 5, 6 + atlas on unit 13.
    void bindForLighting(const glm::mat4& view_mat);

    // Dispatch vsmMarkPagesC.glsl at half resolution and queue async readback of requested pages.
    void markVisiblePages(LLRenderTarget* gbuf, S32 vp_w, S32 vp_h);

    // Unbind texture unit 13 and advance the persistent SSBO ring slot with a GLsync fence.
    void finishLighting();

private:
    static constexpr U32 kRingFrames           = 12;
    static constexpr U32 kReadbackFrames       = 6;
    static constexpr U32 kFacesPerPoint        = 6;
    static constexpr U32 kMaxPagesPerFaceAxis  = vkstorm::slang::kVsmMaxPointPagesPerAxis; // 8 (up to 1024x1024 virtual/face)
    static constexpr U32 kMaxPagesPerFace      = kMaxPagesPerFaceAxis * kMaxPagesPerFaceAxis; // 64
    static constexpr U32 kMaxPagesPerPoint     = kFacesPerPoint * kMaxPagesPerFace;        // 384
    static constexpr U32 kMaxPointSlots        = vkstorm::slang::kVsmMaxViews / kFacesPerPoint; // 128 simultaneous lights
    static_assert(kMaxPointSlots * kMaxPagesPerPoint <= vkstorm::slang::kVsmMaxVirtualPages);
    static constexpr U32 kMaxPagesPerFrame     = 64;
    static constexpr F32 kPageBudgetMs         = 3.0f;

    // 16x64 strip (1024 pages) of transient dynamic-avatar rectangles outside the static scene LRU (3072 pages).
    // All avatars (local, remote, and standalone animesh) composite here at current-frame pose over
    // copied static scene depth so no multi-frame stale avatar silhouette ever survives in kScenePages.
    static constexpr U32 kScratchRows  = 16;
    static constexpr U32 kScratchPages = vkstorm::slang::kVsmPoolPagesPerAxis * kScratchRows;
    static constexpr U32 kScenePages   = vkstorm::slang::kVsmMaxPhysicalPages - kScratchPages;
    static_assert(vkstorm::slang::kVsmPoolPagesPerAxis % kMaxPagesPerFaceAxis == 0 &&
                  kScratchRows % kMaxPagesPerFaceAxis == 0 && kScenePages > 0);
    struct Overlay { U32 vp, source, destination; bool local; };
    std::vector<Overlay> mOverlays;

    struct PhysicalPage
    {
        S32 ownerVirtualPage = -1; // index into mPageTableCpu, or -1 if free
        U32 lastUsedFrame    = 0;
    };

    struct PointLightSlot
    {
        LLPointer<LLDrawable> drawable;
        LLVector3 originAgent;
        F32 radius            = 0.f;
        U32 pagesPerAxis      = vkstorm::slang::kVsmPointPagesPerAxis; // 2 (256), 4 (512), or 8 (1024)
        U32 slotIndex         = 0;   // 0..kMaxPointSlots-1
        U32 lastSeenFrame     = 0;
        U32 assignedFrame     = 0;   // reject delayed feedback from the previous owner
        U32 axisChangedFrame  = 0;   // reject in-flight feedback encoded with an older pagesPerAxis
        bool valid            = false;
    };

    S32 allocatePhysicalPage(S32 virtual_page_idx, const std::vector<U8>& admitted);
    void harvestReadbacks();
    void remapSlotRequests(U32 slot_idx, U32 old_axis, U32 new_axis);
    void releasePages(U32 slot_idx, bool keep_requests);
    void markSlotDirty(U32 slot_idx);
    void freeLightSlot(U32 slot_idx);
    void renderVirtualPage(const PointLightSlot& slot, U32 face, U32 px, U32 py, U32 phys_idx, LLCamera& base_cam,
                           bool pose = false, U32 width = 1u, U32 height = 1u);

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

    GLsync mLightingFences[kRingFrames] = {};
    GLsync mReadbackFences[kReadbackFrames] = {};
    U32 mRingSlot        = 0;
    U32 mReadbackWrite   = 0;
    U32 mReadbackFrame[kReadbackFrames] = {};
    U32 mFrameCounter    = 1;

    std::vector<PhysicalPage> mPhysPages;
    std::vector<U32> mPageTableCpu;       // kVsmMaxVirtualPages entries (kVsmPageAllocatedBit | physIdx)
    std::vector<U8> mVirtualPageDirty;    // 1 if virtual page needs redraw
    std::vector<U32> mVirtualPageReqFrame;// last frame GPU requested this virtual page
    std::vector<U32> mPageWaitFrames;     // consecutive eligible frames without service, including misses
    std::vector<PointLightSlot> mSlots;
    std::unordered_map<const LLDrawable*, U32> mDrawableToSlot;
    U32 mLastDirtyShifts = 0;

    bool mReady     = false;
    bool mAttempted = false;
};
