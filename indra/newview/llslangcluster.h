// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

#pragma once

#include "llgl.h"
#include "llslangbindings.h"
#include <vector>

class LLCamera;
class LLRenderTarget;

// Stage 3.1: Standalone GL 4.6 Core Slang->GLSL clustered deferred point-light pass.
// Owns triple-buffered persistent-mapped PerViewUBO + LightListSSBO rings and
// GPU-resident ClusterGridSSBO / ClusterIndexSSBO buffers driven by lightClusterC.glsl.
class LLClusteredLighting
{
public:
    LLClusteredLighting() = default;
    ~LLClusteredLighting();

    LLClusteredLighting(const LLClusteredLighting&) = delete;
    LLClusteredLighting& operator=(const LLClusteredLighting&) = delete;

    // Load standalone Slang-generated GLSL 460 programs and allocate persistent SSBOs/UBOs.
    // Safe to call repeatedly (e.g. on shader reload); returns true when ready to run.
    bool init();

    // Release all GL programs, buffers, and sync fences (call on shutdown / shader unload).
    void release();

    bool ready() const { return mReady; }

    // All lights can overlap one cell. Until the shader supports overflow,
    // route any excess points through the existing box/fullscreen paths.
    static constexpr U32 kBatchLimit = vkstorm::slang::kMaxLightsPerCluster;
    static_assert(kBatchLimit <= vkstorm::slang::kMaxGpuLights);

    // Call once, immediately before diverting the first eligible point in
    // this view. A false result leaves all points with the ordinary renderer.
    bool tryAcquire();

    // Dispatch only a nonempty, admitted list of at most kBatchLimit lights.
    void dispatchAndRender(const LLCamera& camera,
                           const std::vector<vkstorm::slang::GpuLight>& lights,
                           bool classic_mode,
                           LLRenderTarget* gbuf,
                           U32 light_func_tex);

private:
    static constexpr U32 kRingFrames = 3;

    U32 mClusterProg  = 0;
    U32 mLightingProg = 0;
    U32 mEmptyVAO     = 0;

    U32 mPerViewUBO      = 0;
    U32 mLightListSSBO   = 0;
    U32 mClusterGridSSBO = 0;
    U32 mClusterIdxSSBO  = 0;

    GLsizeiptr mPerViewStride   = 0;
    GLsizeiptr mLightListStride = 0;
    GLsizeiptr mGridStride      = 0;
    GLsizeiptr mIndexStride     = 0;

    U8* mPerViewMapped   = nullptr;
    U8* mLightListMapped = nullptr;

    GLsync mFences[kRingFrames] = { nullptr, nullptr, nullptr };
    U32 mRingSlot   = 0;
    U32 mFrameIndex = 0;
    bool mReady     = false;
    bool mAttempted = false;
};
