// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llmeshbinding.h"
#include "lluuid.h"
#include "m3math.h"
#include "m4math.h"
#include "v3math.h"

#include <cstdint>

class LLFace;
class LLGLTFMaterial;
class LLSpatialGroup;
class LLViewerObject;
class LLViewerRegion;
class LLVOAvatar;
class LLVOVolume;

namespace llmeshscene
{
enum DirtyBits : std::uint32_t
{
    kDirtyNone      = 0u,
    kDirtyPlacement = 1u << 0,
    kDirtyMesh      = 1u << 1,
    kDirtyLook      = 1u << 2,
    kDirtyMedia     = 1u << 3,
    kDirtyMaterial  = 1u << 4,
    kDirtyAll       = 0x1Fu,
};

struct PoseDiagnostics
{
    std::uint64_t verifiedVisits{};
    std::uint64_t missingActor{};
    std::uint64_t missingSkin{};
    std::uint64_t emptyJoints{};
    std::uint64_t nonfiniteTransform{};
};

struct SceneCounters
{
    std::uint64_t registeredVolumes{};
    std::uint64_t readyVolumes{};
    std::uint64_t readyStaticVolumes{};
    std::uint64_t readyRiggedActors{};
    std::uint64_t deferredSliceUploads{};
    std::uint64_t mediaNotifications{};
    std::uint64_t gltfBaseNotifications{};
    std::uint64_t siblingRankUpdates{};
    PoseDiagnostics pose{};
};

// Lifecycle & teardown (display/main thread only)
void reset() noexcept;

// Observer hooks (H13, H14, H15, H18, H21)
void registerOrMarkVolume(LLVOVolume* volume, std::uint32_t dirtyBits = kDirtyAll) noexcept;
void unregisterVolume(LLVOVolume* volume) noexcept;
void notifyVolumeTransformChanged(LLVOVolume* volume) noexcept;
void notifyVolumeMediaChanged(LLVOVolume* volume) noexcept;
void notifyFaceDirty(LLFace* face, std::uint32_t dirtyBits = kDirtyLook) noexcept;
void notifyFaceMediaChanged(LLFace* face) noexcept;
void notifyFaceDestroyed(LLFace* face) noexcept;
void notifyGltfBaseResolved(const LLUUID& materialAssetId) noexcept;
void notifyGltfMaterialInstanceChanged(const LLGLTFMaterial* material) noexcept;
void noteAgentShift(const LLVector3& offset) noexcept;

// Outer-display pre-first-view preparation (#704), synchronous rebuild flush & in-place 5D alpha sort
void prepareDisplay() noexcept;
void syncNewArrivalsBeforeView() noexcept;
void syncDirtyNow() noexcept;
bool tryResortVolumeAlphaGroupInPlace(LLSpatialGroup* group) noexcept;

// Cutover eligibility queries (5B, 5C-1, 5C-2, 5D)
bool eligibleVolume(const LLVOVolume* volume) noexcept;
bool actorReadyForMeshStore(const LLVOAvatar* actor) noexcept;
bool volumeReadyForMeshStore(const LLVOVolume* volume) noexcept;
std::uint8_t regionSlotFor(const LLViewerRegion* region) noexcept;

// Build per-pass UBO view block from active camera/shadow/probe matrices
void populateViewBlock(render::mesh_records::MeshViewBlock& out,
                       const float* cameraViewColMajor16,
                       const float* projectionColMajor16,
                       float shadowTargetWidth = 0.f,
                       float nearClip = 0.1f,
                       float minimumAlpha = 0.f,
                       float highlightChannel = 0.f) noexcept;

SceneCounters counters() noexcept;
} // namespace llmeshscene
