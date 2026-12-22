// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "stdtypes.h"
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
// from rebuildGeom or from a draw pass. Every hook below is a cheap early return while the journal is off.
//
// Off by default (debug setting RenderMeshStoreJournal). All entry points run on the main thread; a call from
// another thread is ignored and counted.
namespace llmeshscene
{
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

// Drops every entry and releases its ranges and rows (LLPipeline::cleanup, setting turned off).
void reset() noexcept;

// What changed. `flags` are LLDrawable::EDrawableFlags rebuild bits.
void noteRebuild(LLDrawable* drawable, std::uint32_t flags) noexcept;
void noteMoved(LLDrawable* drawable) noexcept;
void noteTextured(LLDrawable* drawable) noexcept;
void noteAgentShift(const LLVector3& offset) noexcept;
void unregisterVolume(LLVOVolume* volume) noexcept;
void notifyFaceDirty(LLFace* face) noexcept;
void notifyFaceMediaChanged(LLFace* face) noexcept;
void notifyGltfBaseResolved(const LLUUID& materialAssetId) noexcept;
void notifyGltfMaterialInstanceChanged(const LLGLTFMaterial* material) noexcept;

// The single publication of a display, before the first view.
void prepareDisplay() noexcept;

// A face is ready only when its binding is published: the slice is resident and both rows were copied.
bool faceReady(const LLFace* face) noexcept;

Stats stats() noexcept;
} // namespace llmeshscene
