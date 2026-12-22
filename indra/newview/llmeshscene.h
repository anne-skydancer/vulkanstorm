// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "stdtypes.h"
#include <atomic>
#include <cstdint>

class LLDrawable;
class LLFace;
class LLGLTFMaterial;
class LLUUID;
class LLVOVolume;
class LLVector3;

// Area 5, stage 5A: the scene side of the GPU mesh store. It keeps one journal of what changed, and once per
// frame, at the scene publication point (llscene::Publication::prepare, inside LLPipeline::prepareScene), it
// brings the store, the Placement rows and the Look rows up to date. Nothing here draws, and nothing is called
// from rebuildGeom or from a draw pass.
//
// Off by default (debug setting RenderMeshStoreJournal). While it is off every hook below is one inline load and
// branch. Hooks run on the main thread; a call from another thread is ignored, except unregisterVolume, which is
// queued and applied at the next publication.
//
// The owners keep a CPU copy of the row they last wrote (208 B per volume, 176 B per face) to detect a change;
// the row tables keep none. The copies are charged to the ledger (domain SceneCopies).
namespace llmeshscene
{
extern std::atomic<bool> sActive;

struct Stats
{
    std::uint64_t volumes{};      // registered volumes
    std::uint64_t faces{};        // faces with a binding
    std::uint64_t readyFaces{};   // bindings whose slice and rows are all published
    std::uint64_t rowsPublished{};
    std::uint64_t rowsCarried{};
    std::uint64_t slices{};       // distinct resident slices
    std::uint64_t references{};   // references on them (one per consuming face)
};

// Drops every entry and releases its ranges and rows (LLPipeline::cleanup, setting turned off). Deactivates.
void reset() noexcept;

// What changed. `flags` are LLDrawable::EDrawableFlags rebuild bits.
void noteRebuildActive(LLDrawable* drawable, std::uint32_t flags) noexcept;
void noteMovedActive(LLDrawable* drawable) noexcept;
void noteTexturedActive(LLDrawable* drawable) noexcept;
void noteGeometryBuiltActive(LLDrawable* drawable) noexcept;
void noteAgentShiftActive() noexcept;
void unregisterVolumeActive(LLVOVolume* volume) noexcept;
void notifyFaceDirtyActive(LLFace* face) noexcept;
void notifyFaceAnimatedActive(LLFace* face) noexcept;
void notifyGltfBaseResolvedActive(const LLUUID& materialAssetId) noexcept;
void notifyGltfMaterialInstanceChangedActive(const LLGLTFMaterial* material) noexcept;

inline bool active() noexcept { return sActive.load(std::memory_order_relaxed); }

inline void noteRebuild(LLDrawable* drawable, std::uint32_t flags) noexcept { if (active()) noteRebuildActive(drawable, flags); }
inline void noteMoved(LLDrawable* drawable) noexcept { if (active()) noteMovedActive(drawable); }
inline void noteTextured(LLDrawable* drawable) noexcept { if (active()) noteTexturedActive(drawable); }
// LLPipeline::updateGeom finished a drawable's rebuild: what the journal read earlier may have been stale.
inline void noteGeometryBuilt(LLDrawable* drawable) noexcept { if (active()) noteGeometryBuiltActive(drawable); }
inline void noteAgentShift(const LLVector3&) noexcept { if (active()) noteAgentShiftActive(); }
inline void unregisterVolume(LLVOVolume* volume) noexcept { if (active()) unregisterVolumeActive(volume); }
// One face's texture, pool or media changed: its Look and the ranks of its siblings are rebuilt.
inline void notifyFaceDirty(LLFace* face) noexcept { if (active()) notifyFaceDirtyActive(face); }
inline void notifyFaceMediaChanged(LLFace* face) noexcept { notifyFaceDirty(face); }
// One face's texture animation matrix moved: only that face's Look is rebuilt.
inline void notifyFaceAnimated(LLFace* face) noexcept { if (active()) notifyFaceAnimatedActive(face); }
inline void notifyGltfBaseResolved(const LLUUID& id) noexcept { if (active()) notifyGltfBaseResolvedActive(id); }
inline void notifyGltfMaterialInstanceChanged(const LLGLTFMaterial* m) noexcept { if (active()) notifyGltfMaterialInstanceChangedActive(m); }

// The single publication of a display, before the first view.
void prepareDisplay() noexcept;

// Scaffolding for 5B and 5C-1, which read the store. A face is ready only when its binding is published:
// the slice is resident and both rows were copied.
bool faceReady(const LLFace* face) noexcept;

Stats stats() noexcept;
} // namespace llmeshscene
