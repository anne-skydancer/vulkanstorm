// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llmeshbinding.h"
#include "llspatialpartition.h"

#include <cstdint>
#include <span>
#include <vector>

class LLColor4;
class LLFace;
class LLGLSLShader;
class LLViewerTexture;

namespace llmeshdraw
{
int mapHighlightChannelToGltfSlot() noexcept;

struct SubmissionCounters
{
    std::uint64_t batchesIssued{};
    std::uint64_t drawsSubmitted{};
    std::uint64_t commandsEmitted{};
    std::uint64_t instancedMerges{};
    std::uint64_t pulledDraws{};
    std::uint64_t streamedDraws{};
    std::uint64_t flushFailures{};
    std::uint64_t ssboReflectionDeclines{};
};

// Companion program lifecycle (called from LLViewerShaderMgr)
void loadMeshStoreCompanions(std::span<LLGLSLShader* const> localCasters = {},
                             std::span<LLGLSLShader* const> tintCasters = {});
void unloadMeshStoreCompanions() noexcept;
bool companionsReady() noexcept;

// Direct program uniform propagation for local projector/point casters & DoF alpha cut
void propagateLampLens(LLGLSLShader& baseShader, const float* plane) noexcept;
void propagateTintFace(LLGLSLShader& baseShader, float slot, float x, float y) noexcept;
void propagateMinimumAlpha(LLGLSLShader& baseShader, float minAlpha) noexcept;

// Variant selection (<256 pulled SSBO vs >=256 VAO stream, with H12 fallback)
LLGLSLShader* selectVariant(LLGLSLShader& baseShader,
                            const llmeshscene::FaceBinding& binding) noexcept;
bool canDraw(const LLDrawInfo& params, LLGLSLShader& baseShader) noexcept;
bool canDrawFaceInAllPasses(const LLFace& face) noexcept;

// 5B: Directional sun & local shadow casters
bool submitSunSolidBatches(const U32* types, U32 passCount, LLGLSLShader& baseShader);
U32 submitUntexturedRange(LLCullResult::drawinfo_iterator first,
                          LLCullResult::drawinfo_iterator end,
                          LLGLSLShader& baseShader,
                          bool rigged,
                          bool pbrDoubleSidedCheck);

// 5B / 5C-1 / 5C-2: Simple, Fullbright, Shiny, Glow, Alpha-Mask & Shadow-Mask ranges
U32 submitSimpleOrMaskRange(LLCullResult::drawinfo_iterator first,
                            LLCullResult::drawinfo_iterator end,
                            LLGLSLShader& baseShader,
                            bool rigged,
                            bool batchTextures,
                            bool hasMinimumAlpha,
                            bool isFullbrightShiny,
                            bool isShadowMask,
                            S32 sunUp = 0,
                            F32 shadowTargetWidth = 0.f,
                            F32 shadowSolidAlpha = 1.f);

// 5B / 5C-1 / 5C-2: PBR Opaque, PBR Alpha-Mask, PBR Glow & PBR Shadow-Mask ranges
U32 submitPbrRange(LLCullResult::drawinfo_iterator first,
                   LLCullResult::drawinfo_iterator end,
                   LLGLSLShader& baseShader,
                   bool rigged,
                   bool isGlowPass = false,
                   bool isShadowMask = false,
                   S32 sunUp = 0,
                   F32 shadowTargetWidth = 0.f);

// 5B: Shadow PASS_ALPHA (blended shadow casters + tint transmission)
bool submitShadowAlphaSingle(LLDrawInfo& params,
                             LLGLSLShader& baseShader,
                             bool rigged,
                             bool isPbr,
                             S32 sunUp,
                             F32 shadowTargetWidth,
                             F32 minimumAlpha,
                             F32 solidAlpha);

// 5C-1 / 5C-2: Legacy 12-pass Blinn-Phong Materials (static & rigged)
U32 submitLegacyMaterialRange(LLCullResult::drawinfo_iterator first,
                              LLCullResult::drawinfo_iterator end,
                              LLGLSLShader& baseShader,
                              bool rigged);

// 5C-1 / 5C-2: Legacy Bump (G-buffer PASS_BUMP and post-deferred PASS_POST_BUMP with PrivateUV)
U32 submitBumpDeferredRange(LLCullResult::drawinfo_iterator first,
                            LLCullResult::drawinfo_iterator end,
                            LLGLSLShader& baseShader,
                            bool rigged,
                            S32 diffuseChannel,
                            S32 bumpChannel);
U32 submitPostBumpRange(LLCullResult::drawinfo_iterator first,
                        LLCullResult::drawinfo_iterator end,
                        LLGLSLShader& baseShader,
                        bool rigged);

// 5C-1 / 5C-2: Forward & Stochastic Alpha + Alpha Emissives (H17, H19, H21)
U32 submitAlphaRange(LLSpatialGroup::drawmap_elem_t::iterator first,
                     LLSpatialGroup::drawmap_elem_t::iterator end,
                     LLGLSLShader*& ioCurrentShader,
                     LLGLSLShader& targetBaseShader,
                     bool rigged,
                     bool stochasticPass,
                     bool alphaOnlyPass,
                     bool depthSeedPass,
                     bool motionCollecting,
                     F32 stochasticBaseUnits,
                     U32 stochasticMasksTex,
                     U32& ioStochasticOffsetRank,
                     bool& ioAlphaOnlyLightBound);
bool submitAlphaEmissiveOne(LLDrawInfo& draw,
                            LLGLSLShader& baseShader,
                            bool rigged,
                            bool isPbr);
bool submitDebugAlphaHighlight(const LLDrawInfo& params, const LLColor4& color);

// 5C-1 / 5C-2 / 5D (H2): Build-mode face selection highlight without mVertexBufferGLTF cloning
bool submitSelectedFace(LLFace& face, LLViewerTexture* image, const LLColor4& color);

SubmissionCounters counters() noexcept;
void resetCounters() noexcept;
} // namespace llmeshdraw
