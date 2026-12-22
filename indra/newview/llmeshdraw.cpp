// SPDX-License-Identifier: GPL-3.0-or-later
#include "llviewerprecompiledheaders.h"

#include "llmeshdraw.h"

#include "lldrawable.h"
#include "lldrawpool.h"
#include "lldrawpoolalpha.h"
#include "lldrawpoolbump.h"
#include "llface.h"
#include "llfetchedgltfmaterial.h"
#include "llgeometrydevice.h"
#include "llgeometrydraw.h"
#include "llglslshader.h"
#include "lllocalshadows.h"
#include "llmaterial.h"
#include "llmeshgl46.h"
#include "llmeshscene.h"
#include "llrender.h"
#include "llrendertarget.h"
#include "llsky.h"
#include "llstochasticlayerrank.h"
#include "llsurfacebindings.h"
#include "lltextureentry.h"
#include "llvertexbuffer.h"
#include "llviewercamera.h"
#include "llviewershadermgr.h"
#include "llviewertexture.h"
#include "llviewertexturelist.h"
#include "llvoavatar.h"
#include "llvosky.h"
#include "llvovolume.h"
#include "pipeline.h"
#include "glm/gtc/type_ptr.hpp"

#if LL_HAS_GL46_DEVICE
#include "llgeometrygl.h"
#include "llgl46entry.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// Defined in llviewershadermgr.cpp without header externs for internal variants
extern LLGLSLShader gSkinnedOcclusionProgram;
extern LLGLSLShader gSkinnedHighlightProgram;
extern LLGLSLShader gDeferredSkinnedDiffuseProgram;
extern LLGLSLShader gDeferredSkinnedDiffuseAlphaMaskProgram;
extern LLGLSLShader gDeferredSkinnedBumpProgram;
extern LLGLSLShader gDeferredSkinnedShadowProgram;
extern LLGLSLShader gDeferredSkinnedTreeShadowProgram;
extern LLGLSLShader gDeferredSkinnedShadowAlphaMaskProgram;
extern LLGLSLShader gDeferredSkinnedShadowGLTFAlphaMaskProgram;
extern LLGLSLShader gDeferredSkinnedShadowGLTFAlphaBlendProgram;
extern LLGLSLShader gDeferredSkinnedShadowFullbrightAlphaMaskProgram;
extern LLGLSLShader gDeferredSkinnedAlphaProgram;
extern LLGLSLShader gDeferredSkinnedAlphaImpostorProgram;
extern LLGLSLShader gDeferredSkinnedEmissiveProgram;
extern LLGLSLShader gDeferredSkinnedFullbrightShinyProgram;
extern LLGLSLShader gDeferredSkinnedFullbrightProgram;
extern LLGLSLShader gDeferredSkinnedFullbrightAlphaMaskProgram;
extern LLGLSLShader gDeferredSkinnedFullbrightAlphaMaskAlphaProgram;
extern LLGLSLShader gDeferredMaterialProgram[LLMaterial::SHADER_COUNT * 2];
extern LLGLSLShader gDeferredMaterialStochasticProgram[LLMaterial::SHADER_COUNT * 2];
extern LLGLSLShader gDeferredAlphaStochasticProgram[2];
extern LLGLSLShader gDeferredFullbrightAlphaMaskAlphaStochasticProgram[2];
extern LLGLSLShader gDeferredPBRAlphaStochasticProgram[2];
extern LLGLSLShader gPBRGlowProgram;
extern LLGLSLShader gPBRGlowSkinnedProgram;
extern LLGLSLShader gDeferredPBROpaqueProgram;
extern LLGLSLShader gDeferredSkinnedPBROpaqueProgram;
extern LLGLSLShader gDeferredPBRAlphaProgram;
extern LLGLSLShader gDeferredSkinnedPBRAlphaProgram;
extern LLGLSLShader gSkinnedObjectBumpProgram;

namespace llmeshdraw
{
int mapHighlightChannelToGltfSlot() noexcept
{
    switch (LLPipeline::sRenderHighlightTextureChannel)
    {
    case LLRender::BASECOLOR_MAP:
        return LLGLTFMaterial::GLTF_TEXTURE_INFO_BASE_COLOR;
    case LLRender::GLTF_NORMAL_MAP:
        return LLGLTFMaterial::GLTF_TEXTURE_INFO_NORMAL;
    case LLRender::METALLIC_ROUGHNESS_MAP:
        return LLGLTFMaterial::GLTF_TEXTURE_INFO_METALLIC_ROUGHNESS;
    case LLRender::EMISSIVE_MAP:
        return LLGLTFMaterial::GLTF_TEXTURE_INFO_EMISSIVE;
    default:
        return 0;
    }
}

#if !LL_HAS_GL46_DEVICE
void loadMeshStoreCompanions(std::span<LLGLSLShader* const>, std::span<LLGLSLShader* const>) {}
void unloadMeshStoreCompanions() noexcept {}
bool companionsReady() noexcept { return false; }
void propagateLampLens(LLGLSLShader&, const float*) noexcept {}
void propagateTintFace(LLGLSLShader&, float, float, float) noexcept {}
void propagateMinimumAlpha(LLGLSLShader&, float) noexcept {}
LLGLSLShader* selectVariant(LLGLSLShader&, const llmeshscene::FaceBinding&) noexcept { return nullptr; }
bool canDraw(const LLDrawInfo&, LLGLSLShader&) noexcept { return false; }
bool canDrawFaceInAllPasses(const LLFace&) noexcept { return false; }
bool submitSunSolidBatches(const U32*, U32, LLGLSLShader&) { return false; }
U32 submitUntexturedRange(LLCullResult::drawinfo_iterator, LLCullResult::drawinfo_iterator, LLGLSLShader&, bool, bool) { return 0; }
U32 submitSimpleOrMaskRange(LLCullResult::drawinfo_iterator, LLCullResult::drawinfo_iterator, LLGLSLShader&, bool, bool, bool, bool, bool, S32, F32, F32) { return 0; }
U32 submitPbrRange(LLCullResult::drawinfo_iterator, LLCullResult::drawinfo_iterator, LLGLSLShader&, bool, bool, bool, S32, F32) { return 0; }
bool submitShadowAlphaSingle(LLDrawInfo&, LLGLSLShader&, bool, bool, S32, F32, F32, F32) { return false; }
U32 submitLegacyMaterialRange(LLCullResult::drawinfo_iterator, LLCullResult::drawinfo_iterator, LLGLSLShader&, bool) { return 0; }
U32 submitBumpDeferredRange(LLCullResult::drawinfo_iterator, LLCullResult::drawinfo_iterator, LLGLSLShader&, bool, S32, S32) { return 0; }
U32 submitPostBumpRange(LLCullResult::drawinfo_iterator, LLCullResult::drawinfo_iterator, LLGLSLShader&, bool) { return 0; }
U32 submitAlphaRange(LLSpatialGroup::drawmap_elem_t::iterator, LLSpatialGroup::drawmap_elem_t::iterator, LLGLSLShader*&, LLGLSLShader&, bool, bool, bool, bool, bool, F32, U32, U32&, bool&) { return 0; }
bool submitAlphaEmissiveOne(LLDrawInfo&, LLGLSLShader&, bool, bool) { return false; }
bool submitDebugAlphaHighlight(const LLDrawInfo&, const LLColor4&) { return false; }
bool submitSelectedFace(LLFace&, LLViewerTexture*, const LLColor4&) { return false; }
SubmissionCounters counters() noexcept { return {}; }
void resetCounters() noexcept {}
#else

namespace
{
struct CompanionPair
{
    LLGLSLShader* base{};
    std::unique_ptr<LLGLSLShader> instanced;
    std::unique_ptr<LLGLSLShader> pulled;
};

std::vector<CompanionPair> gCompanions;
SubmissionCounters gCounters{};

// Per-view cached ViewBinding: keys ONLY on (displaySerial, mv, proj, nearClip) with zero per-run scalars (S5).
struct CachedViewUpload
{
    std::uint32_t displaySerial{};
    float mv[16]{};
    float proj[16]{};
    float nearClip{-1.f};
    llgeometry::gl46::GlMeshRuntime::ViewBinding binding{};

    void invalidate() noexcept
    {
        binding = {};
        displaySerial = 0;
    }

    llgeometry::gl46::GlMeshRuntime::ViewBinding acquire(llgeometry::gl46::GlMeshRuntime& rt,
                                                         float nearZ) noexcept
    {
        llmeshscene::syncNewArrivalsBeforeView();
        const float* curMv = gGLModelView;
        const float* curProj = glm::value_ptr(gGL.getProjectionMatrix());
        if (binding &&
            displaySerial == rt.displaySerial() &&
            nearClip == nearZ &&
            std::memcmp(mv, curMv, sizeof(mv)) == 0 &&
            std::memcmp(proj, curProj, sizeof(proj)) == 0)
        {
            return binding;
        }

        render::mesh_records::MeshViewBlock block{};
        llmeshscene::populateViewBlock(block, curMv, curProj, nearZ);
        auto uploaded = rt.uploadViewBlock(block, /*allowReserve=*/true);
        if (!uploaded)
        {
            return {};
        }

        displaySerial = rt.displaySerial();
        std::memcpy(mv, curMv, sizeof(mv));
        std::memcpy(proj, curProj, sizeof(proj));
        nearClip = nearZ;
        binding = uploaded;
        return binding;
    }
};

CachedViewUpload gCachedView;

float currentNearClip() noexcept
{
    const auto* cam = LLViewerCamera::getInstance();
    return cam ? cam->getNear() : 0.1f;
}

void setStochasticPolygonOffset(F32 baseUnits, U32 rank, U32& ioOffsetRank) noexcept
{
    if (rank != ioOffsetRank)
    {
        ioOffsetRank = rank;
        constexpr F32 kAlphaStOffsetFactor = -1.f / 256.f;
        glPolygonOffset(kAlphaStOffsetFactor, LLStochasticLayerRank::units(baseUnits, rank));
    }
}

void setStochasticCoverageSeed(LLGLSLShader& shader, U32 seed) noexcept
{
    const GLint location = shader.getUniformLocation(LLShaderMgr::ALPHA_ST_SEED);
    if (location < 0) return;
    shader.mValue.erase(location);
    glUniform1i(location, static_cast<GLint>(seed));
}

bool alphaOnlyMaterialCanGlare(const LLDrawInfo& draw) noexcept
{
    if (!draw.mMaterial || draw.mFullbright) return false;
    return draw.mSpecColor.mV[0] > 0.f || draw.mSpecColor.mV[1] > 0.f || draw.mSpecColor.mV[2] > 0.f ||
           draw.mEnvIntensity > 0.f;
}

void bindStochasticMaskTexture(LLGLSLShader& shader, U32 masksTex) noexcept
{
    if (!masksTex) return;
    const S32 channel = shader.enableTexture(LLShaderMgr::STOCH_MASKS);
    if (channel > -1)
    {
        gGL.getTexUnit(channel)->bindManual(LLTexUnit::TT_TEXTURE, masksTex);
    }
}

void syncFullbrightShinyState(LLGLSLShader& chosen) noexcept
{
    const S32 expCh = chosen.enableTexture(LLShaderMgr::EXPOSURE_MAP);
    if (expCh > -1)
    {
        gGL.getTexUnit(expCh)->bind(&gPipeline.mExposureMap);
    }
    LLCubeMap* cubeMap = gSky.mVOSkyp ? gSky.mVOSkyp->getCubeMap() : nullptr;
    if (cubeMap && !LLPipeline::sReflectionProbesEnabled)
    {
        const S32 cubeCh = chosen.enableTexture(LLViewerShaderMgr::ENVIRONMENT_MAP, LLTexUnit::TT_CUBE_MAP);
        if (cubeCh > -1)
        {
            gGL.getTexUnit(cubeCh)->bind(cubeMap);
        }
        chosen.enableTexture(LLViewerShaderMgr::DIFFUSE_MAP);
        gGL.getTexUnit(0)->activate();
    }

    LLMatrix4 mat;
    mat.initRows(LLVector4(gGLModelView + 0),
                 LLVector4(gGLModelView + 4),
                 LLVector4(gGLModelView + 8),
                 LLVector4(gGLModelView + 12));
    LLVector3 vec = LLVector3(gShinyOrigin) * mat;
    LLVector4 vec4(vec, gShinyOrigin.mV[3]);
    chosen.uniform4fv(LLViewerShaderMgr::SHINY_ORIGIN, 1, vec4.mV);

    if (LLPipeline::sReflectionProbesEnabled)
    {
        gPipeline.bindReflectionProbes(chosen);
    }
    else
    {
        gPipeline.setEnvMat(chosen);
    }
}

GLuint resolveAuxBuffer(llgeometry::gl46::GlMeshRuntime& rt,
                        const llmeshscene::FaceBinding& b,
                        bool positionsOnly,
                        bool rigged,
                        bool isPostBump) noexcept
{
    if (isPostBump)
    {
        return b.hasPrivateBumpUv ? rt.privateUvs().pageBuffer(b.privateUvPage) : 0u;
    }
    if (rigged && !positionsOnly && b.slice.schema.original)
    {
        try
        {
            return rt.store().pageBuffers(b.slice.page).original;
        }
        catch (...)
        {
            return 0u;
        }
    }
    return 0u;
}

render::mesh_records::BatchKey makeBatchKey(GLuint program,
                                            bool pulled,
                                            const llmeshscene::FaceBinding& b,
                                            GLuint auxBuf,
                                            std::uint8_t rank = 0,
                                            std::uint32_t slotMask = 1u,
                                            std::uint32_t stateGroup = 0u) noexcept
{
    render::mesh_records::BatchKey key{};
    key.program = program;
    key.pulledRoute = pulled;
    key.meshPage = b.slice.page;
    key.placementPage = b.placement.page;
    key.lookPage = b.look.page;
    key.auxStreamPage = auxBuf;
    key.indexBytes = b.slice.schema.indexBytes;
    key.stochasticRank = rank;
    key.usedSlotMask = slotMask;
    key.stateGroup = stateGroup;
    return key;
}

// Reusable scratch accumulator for one homogeneous BatchKey run.
struct BatchAccumulator
{
    std::vector<render::mesh_records::OrderRecord> orders;
    std::vector<render::mesh::IndirectCommand> commands;

    void clear() noexcept
    {
        orders.clear();
        commands.clear();
    }

    void push(const llmeshscene::FaceBinding& b,
              bool pulled,
              std::uint8_t texSlot,
              std::uint32_t subIndexOffset = 0,
              std::uint32_t subIndexCount = 0,
              const std::uint8_t* overrideTint = nullptr)
    {
        const std::uint32_t idxCount = subIndexCount ? subIndexCount : b.slice.indices;
        const std::uint32_t firstSrcTri = subIndexOffset / 3u;
        auto ord = b.makeOrder(texSlot, 0, firstSrcTri, 0u);
        if (overrideTint)
        {
            std::memcpy(ord.tint, overrideTint, 4);
        }
        orders.push_back(ord);

        render::mesh::IndirectCommand cmd{};
        cmd.count = idxCount;
        cmd.instances = 1u;
        cmd.firstIndex = b.slice.index + subIndexOffset;
        cmd.baseVertex = pulled ? 0 : static_cast<std::int32_t>(b.slice.vertex);
        cmd.baseInstance = 0u; // populated once baseInstance is allocated
        commands.push_back(cmd);
    }

    bool full() const noexcept { return orders.size() >= render::mesh_records::kMaxOrderRun; }

    struct NoMotion { void operator()() const noexcept {} };
    template<class BeforeIssue = NoMotion>
    bool flush(llgeometry::gl46::GlMeshRuntime& rt,
               const render::mesh_records::BatchKey& key,
               const llgeometry::gl46::GlMeshRuntime::ViewBinding& viewUbo,
               GLuint auxBuffer,
               bool positionsOnly,
               bool weighted, BeforeIssue beforeIssue = {}) noexcept
    {
        if (orders.empty() || !viewUbo)
        {
            clear();
            return false;
        }

        auto alloc = rt.uploadOrders(orders, /*allowReserve=*/true);
        if (!alloc)
        {
            clear();
            return false;
        }

        const auto count = render::mesh::packInstances(commands, alloc.baseInstance);
        const auto merged = orders.size() - count;
        commands.resize(count);

        gGL.syncMatrices();
        auto* indirect = llgeometry::active() ? llgeometry::indirectQueue() : nullptr;
        const bool ok = rt.issueBatch(indirect,
                                      llgeometry::nextFenceSerial(),
                                      key,
                                      viewUbo,
                                      alloc.buffer,
                                      auxBuffer,
                                      positionsOnly,
                                      weighted,
                                      commands.data(),
                                      static_cast<std::uint32_t>(commands.size()),
                                      LLVertexBuffer::boundVertexArray(), beforeIssue);
        if (ok)
        {
            ++gCounters.batchesIssued;
            gCounters.drawsSubmitted += orders.size();
            gCounters.commandsEmitted += commands.size();
            gCounters.instancedMerges += merged;
            if (key.pulledRoute) gCounters.pulledDraws += orders.size();
            else gCounters.streamedDraws += orders.size();
        }
        else
        {
            ++gCounters.flushFailures;
            LL_WARNS_ONCE("MeshStore") << "Area 5 batch flush failed; falling back where legacy buffer is present" << LL_ENDL;
        }
        clear();
        return ok;
    }
};

BatchAccumulator& scratchBatch() noexcept
{
    static BatchAccumulator sAcc;
    return sAcc;
}

bool buildOneCompanion(LLGLSLShader& base,
                       LLGLSLShader& out,
                       const char* meshVertexFile,
                       std::span<const std::pair<const char*, const char*>> extraDefines,
                       bool pulledVariant,
                       const llgeometry::gl46::ProgramStorageLimits& limits)
{
    if (!base.isComplete() || base.mShaderFiles.empty() || base.mShaderFiles[0].second != GL_VERTEX_SHADER)
    {
        return false;
    }

    out.mName = std::string(pulledVariant ? "MeshPull " : "MeshStream ") + base.mName;
    out.mFeatures = base.mFeatures;
    out.mDefines = base.mDefines;
    out.mShaderFiles = base.mShaderFiles;
    out.mShaderLevel = base.mShaderLevel;
    out.mShaderGroup = base.mShaderGroup;
    out.mIsMeshStoreProgram = true;

    out.mShaderFiles[0].first = meshVertexFile;
    out.mDefines.erase("LL_POSE_RING_V1");
    for (const auto& kv : extraDefines)
    {
        out.addPermutation(kv.first, kv.second);
    }
    if (pulledVariant)
    {
        out.addPermutation("MESH_PULL", "1");
    }

    // Save post-link feature flags (alpha lighting hack & single-unit inlined skinning).
    const bool savedHasLighting = base.mFeatures.hasLighting;
    const bool savedCalcLighting = base.mFeatures.calculatesLighting;
    const bool savedObjSkinning = base.mFeatures.hasObjectSkinning;

    // Do not attach separate objectSkinV/objectSkinRingV vertex objects: meshStore.slang
    // inlines skinning in the single vertex unit (GLSL 4.60 §4.8.1 invariant gl_Position).
    // The dedicated skinned solid shadow, tree shadow and occlusion programs
    // select skinning by filename and feature alone. Their copied defines
    // lack HAS_SKIN, which selects the inline pose in both mesh routes.
    if (savedObjSkinning)
    {
        out.addPermutation("HAS_SKIN", "1");
    }
    out.mFeatures.hasObjectSkinning = false;
    const auto alphaModeIt = base.mDefines.find("DIFFUSE_ALPHA_MODE");
    const bool postLinkLightingHack = base.mFeatures.isAlphaLighting ||
        (alphaModeIt != base.mDefines.end() && alphaModeIt->second == "1");
    if (postLinkLightingHack)
    {
        out.mFeatures.hasLighting = false;
        out.mFeatures.calculatesLighting = false;
    }

    if (!out.createShader() || out.mShaderLevel != base.mShaderLevel)
    {
        out.unload();
        return false;
    }

    out.mFeatures.hasLighting = savedHasLighting;
    out.mFeatures.calculatesLighting = savedCalcLighting;
    out.mFeatures.hasObjectSkinning = savedObjSkinning;

    // Check linked binaries too. A static stage on a rigged draw otherwise
    // silently accepts the submission and casts from the bind pose.
    if (savedObjSkinning &&
        (glGetUniformLocation(out.mProgramObject, "displayPose") < 0 ||
         glGetUniformLocation(out.mProgramObject, "matrixPalette[0]") < 0))
    {
        LL_WARNS_ONCE("ShaderLoading") << out.mName << " missing inline skin palette" << LL_ENDL;
        out.unload();
        return false;
    }

    // H12: Reflect active SSBO blocks per stage against GL limits before admitting this variant.
    llgeometry::gl46::ProgramStorageUsage refl{};
    if (!llgeometry::gl46::reflectProgramStorage(out.mProgramObject, limits, &refl))
    {
        ++gCounters.ssboReflectionDeclines;
        LL_WARNS_ONCE("ShaderLoading") << out.mName << " declined by SSBO reflection (vertex="
                                       << refl.vertexBlocks << "/" << limits.maxVertexBlocks
                                       << ", combined=" << refl.combinedBlocks << "/" << limits.maxCombinedBlocks
                                       << "); retaining legacy vertex buffer fallback for affected faces" << LL_ENDL;
        out.unload();
        return false;
    }

    // Copy one-time static sampler/cutoff bindings that LLViewerShaderMgr initializes post-link.
    if (&base == &gObjectBumpProgram || &base == &gSkinnedObjectBumpProgram)
    {
        static const LLStaticHashedString sTex0("texture0");
        static const LLStaticHashedString sTex1("texture1");
        out.bind();
        out.uniform1i(sTex0, 0);
        out.uniform1i(sTex1, 1);
        out.unbind();
    }
    else if (&base == &gHighlightProgram || &base == &gSkinnedHighlightProgram || &base == &gDeferredHighlightProgram)
    {
        static const LLStaticHashedString sTex0("tex0");
        out.bind();
        out.uniform1i(sTex0, 0);
        out.unbind();
    }
    if (out.getUniformLocation(LLShaderMgr::SHADOW_LOCAL_ALPHA_CUTOFF) >= 0 &&
        base.mDefines.count("LL_LAMP_CLIP_V1") != 0)
    {
        out.bind();
        out.uniform1f(LLShaderMgr::SHADOW_LOCAL_ALPHA_CUTOFF, LLLocalShadowGL::kLocalAlphaCutoff);
        out.unbind();
    }

    out.mUniformsDirty = true;
    return true;
}

void registerCompanionFamily(LLGLSLShader* base,
                             const char* meshVertexFile,
                             std::initializer_list<std::pair<const char*, const char*>> extraDefines,
                             const llgeometry::gl46::ProgramStorageLimits& limits)
{
    if (!base || !base->isComplete()) return;
    base->mMeshInstancedVariant = nullptr;
    base->mMeshPulledVariant = nullptr;

    CompanionPair pair{};
    pair.base = base;
    pair.instanced = std::make_unique<LLGLSLShader>();
    pair.pulled = std::make_unique<LLGLSLShader>();

    const std::span<const std::pair<const char*, const char*>> defs(extraDefines.begin(), extraDefines.size());
    if (buildOneCompanion(*base, *pair.instanced, meshVertexFile, defs, /*pulledVariant=*/false, limits))
    {
        base->mMeshInstancedVariant = pair.instanced.get();
    }
    else
    {
        pair.instanced.reset();
    }

    if (base->mMeshInstancedVariant &&
        buildOneCompanion(*base, *pair.pulled, meshVertexFile, defs, /*pulledVariant=*/true, limits))
    {
        base->mMeshPulledVariant = pair.pulled.get();
    }
    else
    {
        pair.pulled.reset();
    }

    if (pair.instanced || pair.pulled)
    {
        gCompanions.push_back(std::move(pair));
    }
}
} // namespace

void unloadMeshStoreCompanions() noexcept
{
    gCachedView.invalidate();
    for (auto& pair : gCompanions)
    {
        if (pair.base)
        {
            pair.base->mMeshInstancedVariant = nullptr;
            pair.base->mMeshPulledVariant = nullptr;
        }
        if (pair.instanced) pair.instanced->unload();
        if (pair.pulled) pair.pulled->unload();
    }
    gCompanions.clear();
}

bool companionsReady() noexcept
{
    return !gCompanions.empty();
}

void loadMeshStoreCompanions(std::span<LLGLSLShader* const> localCasters,
                             std::span<LLGLSLShader* const> tintCasters)
{
    unloadMeshStoreCompanions();
    if (!LLRender::sGLCoreProfile || gGLManager.mGLVersion < 4.59f || !llgeometry::supportsMeshStore())
    {
        return;
    }

    const auto limits = llgeometry::gl46::queryProgramStorageLimits();

    // 1. Directional sun shadow casters (5B)
    for (LLGLSLShader* s : {&gDeferredShadowProgram, &gDeferredSkinnedShadowProgram})
    {
        registerCompanionFamily(s, "slang/mesh/meshSunShadowV.glsl", {}, limits);
    }
    for (LLGLSLShader* s : {&gDeferredShadowAlphaMaskProgram, &gDeferredSkinnedShadowAlphaMaskProgram,
                            &gDeferredShadowFullbrightAlphaMaskProgram, &gDeferredSkinnedShadowFullbrightAlphaMaskProgram,
                            &gDeferredTreeShadowProgram, &gDeferredSkinnedTreeShadowProgram})
    {
        registerCompanionFamily(s, "slang/mesh/meshSunShadowMaskV.glsl", {}, limits);
    }
    for (LLGLSLShader* s : {&gDeferredShadowGLTFAlphaMaskProgram, &gDeferredSkinnedShadowGLTFAlphaMaskProgram,
                            &gDeferredShadowGLTFAlphaBlendProgram, &gDeferredSkinnedShadowGLTFAlphaBlendProgram})
    {
        registerCompanionFamily(s, "slang/mesh/meshSunShadowMaskV.glsl", {{"GLTF_MASK", "1"}}, limits);
    }

    // 2. Local projector & point shadow casters + transmission tint casters (5B)
    // Order matches lampCasters[0..5] in llviewershadermgr.cpp: solid, tree, mask, fbMask, pbrMask, pbrBlend
    if (localCasters.size() >= 6)
    {
        registerCompanionFamily(localCasters[0], "slang/mesh/meshLocalShadowV.glsl", {}, limits);
        registerCompanionFamily(localCasters[1], "slang/mesh/meshLocalShadowV.glsl", {{"TEXTURED", "1"}}, limits);
        registerCompanionFamily(localCasters[2], "slang/mesh/meshLocalShadowV.glsl", {{"MASKED", "1"}}, limits);
        registerCompanionFamily(localCasters[3], "slang/mesh/meshLocalShadowV.glsl", {{"MASKED", "1"}}, limits);
        registerCompanionFamily(localCasters[4], "slang/mesh/meshLocalShadowV.glsl", {{"MASKED", "1"}, {"GLTF_MASK", "1"}}, limits);
        registerCompanionFamily(localCasters[5], "slang/mesh/meshLocalShadowV.glsl", {{"MASKED", "1"}, {"GLTF_MASK", "1"}}, limits);
    }
    if (tintCasters.size() >= 2)
    {
        registerCompanionFamily(tintCasters[0], "slang/mesh/meshLocalShadowV.glsl", {{"MASKED", "1"}}, limits);
        registerCompanionFamily(tintCasters[1], "slang/mesh/meshLocalShadowV.glsl", {{"MASKED", "1"}, {"GLTF_MASK", "1"}}, limits);
    }

    // 3. Depth prepass / occlusion & Build-mode selection highlight (5C-1, 5C-2, 5D H2)
    for (LLGLSLShader* s : {&gOcclusionProgram, &gSkinnedOcclusionProgram})
    {
        registerCompanionFamily(s, "slang/mesh/meshOcclusionV.glsl", {}, limits);
    }
    for (LLGLSLShader* s : {&gHighlightProgram, &gSkinnedHighlightProgram, &gDeferredHighlightProgram})
    {
        registerCompanionFamily(s, "slang/mesh/meshHighlightV.glsl", {}, limits);
    }

    // 4. G-buffer PBR, Simple/AlphaMask, Bump & Legacy 12-pass Materials (5C-1, 5C-2)
    for (LLGLSLShader* s : {&gDeferredPBROpaqueProgram, &gDeferredSkinnedPBROpaqueProgram})
    {
        registerCompanionFamily(s, "slang/mesh/meshPbrV.glsl", {}, limits);
    }
    for (LLGLSLShader* s : {&gDeferredDiffuseProgram, &gDeferredSkinnedDiffuseProgram,
                            &gDeferredDiffuseAlphaMaskProgram, &gDeferredSkinnedDiffuseAlphaMaskProgram,
                            &gDeferredNonIndexedDiffuseAlphaMaskProgram})
    {
        registerCompanionFamily(s, "slang/mesh/meshDiffuseV.glsl", {}, limits);
    }
    for (LLGLSLShader* s : {&gDeferredBumpProgram, &gDeferredSkinnedBumpProgram})
    {
        registerCompanionFamily(s, "slang/mesh/meshBumpV.glsl", {}, limits);
    }
    for (LLGLSLShader* s : {&gObjectBumpProgram, &gSkinnedObjectBumpProgram})
    {
        registerCompanionFamily(s, "slang/mesh/meshPostBumpV.glsl", {}, limits);
    }
    for (U32 i = 0; i < LLMaterial::SHADER_COUNT * 2; ++i)
    {
        registerCompanionFamily(&gDeferredMaterialProgram[i], "slang/mesh/meshMaterialV.glsl", {}, limits);
        if (gDeferredMaterialStochasticProgram[i].isComplete())
        {
            registerCompanionFamily(&gDeferredMaterialStochasticProgram[i], "slang/mesh/meshMaterialV.glsl", {}, limits);
        }
    }

    // 5. Post-deferred Fullbright, Fullbright Alpha-Mask, Shiny, Glow & PBR Glow (5C-1, 5C-2)
    for (LLGLSLShader* s : {&gDeferredFullbrightProgram, &gDeferredSkinnedFullbrightProgram,
                            &gDeferredFullbrightAlphaMaskProgram, &gDeferredSkinnedFullbrightAlphaMaskProgram,
                            &gDeferredFullbrightAlphaMaskAlphaProgram, &gDeferredSkinnedFullbrightAlphaMaskAlphaProgram,
                            &gDeferredFullbrightAlphaMaskAlphaStochasticProgram[0],
                            &gDeferredFullbrightAlphaMaskAlphaStochasticProgram[1]})
    {
        registerCompanionFamily(s, "slang/mesh/meshFullbrightV.glsl", {}, limits);
    }
    for (LLGLSLShader* s : {&gDeferredEmissiveProgram, &gDeferredSkinnedEmissiveProgram})
    {
        registerCompanionFamily(s, "slang/mesh/meshFullbrightV.glsl", {{"EMISSIVE", "1"}}, limits);
    }
    for (LLGLSLShader* s : {&gDeferredFullbrightShinyProgram, &gDeferredSkinnedFullbrightShinyProgram})
    {
        registerCompanionFamily(s, "slang/mesh/meshFullbrightShinyV.glsl", {}, limits);
    }
    for (LLGLSLShader* s : {&gPBRGlowProgram, &gPBRGlowSkinnedProgram})
    {
        registerCompanionFamily(s, "slang/mesh/meshPbrGlowV.glsl", {}, limits);
    }

    // 6. Forward, Impostor & Stochastic Alpha (5C-1, 5C-2)
    for (LLGLSLShader* s : {&gDeferredAlphaProgram, &gDeferredSkinnedAlphaProgram,
                            &gDeferredAlphaImpostorProgram, &gDeferredSkinnedAlphaImpostorProgram,
                            &gDeferredAlphaStochasticProgram[0], &gDeferredAlphaStochasticProgram[1]})
    {
        registerCompanionFamily(s, "slang/mesh/meshAlphaV.glsl", {}, limits);
    }
    for (LLGLSLShader* s : {&gDeferredPBRAlphaProgram, &gDeferredSkinnedPBRAlphaProgram,
                            &gDeferredPBRAlphaStochasticProgram[0], &gDeferredPBRAlphaStochasticProgram[1]})
    {
        registerCompanionFamily(s, "slang/mesh/meshPbrAlphaV.glsl", {}, limits);
    }

    LL_INFOS("ShaderLoading") << "Loaded " << gCompanions.size()
                              << " Area 5 MeshStore companion families" << LL_ENDL;
}

void propagateLampLens(LLGLSLShader& baseShader, const float* plane) noexcept
{
    static const LLStaticHashedString lens("lampLens");
    for (LLGLSLShader* s : {baseShader.mMeshInstancedVariant, baseShader.mMeshPulledVariant})
    {
        if (!s || !s->mProgramObject) continue;
        const GLint loc = s->getUniformLocation(lens);
        if (loc >= 0)
        {
            glProgramUniform3fv(s->mProgramObject, loc, 1, plane);
        }
    }
}

void propagateTintFace(LLGLSLShader& baseShader, float slot, float x, float y) noexcept
{
    for (LLGLSLShader* s : {baseShader.mMeshInstancedVariant, baseShader.mMeshPulledVariant})
    {
        if (!s || !s->mProgramObject) continue;
        const GLint loc = glGetUniformLocation(s->mProgramObject, "tintFace");
        if (loc >= 0)
        {
            glProgramUniform3f(s->mProgramObject, loc, slot, x, y);
        }
    }
}

void propagateMinimumAlpha(LLGLSLShader& baseShader, float minAlpha) noexcept
{
    for (LLGLSLShader* s : {baseShader.mMeshInstancedVariant, baseShader.mMeshPulledVariant})
    {
        if (!s || !s->isComplete()) continue;
        s->bind();
        s->setMinimumAlpha(minAlpha);
    }
    baseShader.bind();
}

LLGLSLShader* selectVariant(LLGLSLShader& baseShader,
                            const llmeshscene::FaceBinding& binding) noexcept
{
    if (!binding.valid || !binding.slice.vertices || !binding.slice.indices)
    {
        return nullptr;
    }
    using namespace render::mesh_records;
    switch (vertexRoute(binding.slice.vertices,
                        baseShader.mMeshPulledVariant && baseShader.mMeshPulledVariant->isComplete(),
                        baseShader.mMeshInstancedVariant && baseShader.mMeshInstancedVariant->isComplete()))
    {
    case VertexRoute::Pull: return baseShader.mMeshPulledVariant;
    case VertexRoute::Stream: return baseShader.mMeshInstancedVariant;
    case VertexRoute::Unavailable: break;
    }
    return nullptr;
}

// The palette hash does not include bind shape. Keep batches separated
// across different bind transforms even when joint names and poses match.
static bool samePose(const LLDrawInfo& head, const LLDrawInfo& item) noexcept
{
    const auto* a = head.mSkinInfo.get();
    const auto* b = item.mSkinInfo.get();
    return head.mAvatar == item.mAvatar && a && b &&
        (a == b || (a->mHash == b->mHash &&
                    std::memcmp(a->mBindShapeMatrix.getF32ptr(), b->mBindShapeMatrix.getF32ptr(),
                                16 * sizeof(float)) == 0));
}

bool canDraw(const LLDrawInfo& params, LLGLSLShader& baseShader) noexcept
{
    if (LLPipeline::sRenderingHUDs || !params.mCount || !params.mMeshBinding.valid)
    {
        return false;
    }
    if (!llgeometry::meshRuntime() || gCompanions.empty())
    {
        return false;
    }
    // A group built during admission can still have a legacy draw of the
    // opposite skinning class. Keep its original path until it is repacked.
    if (params.mVertexBuffer.notNull() &&
        params.mAvatar.notNull() != params.mMeshBinding.slice.schema.weighted)
    {
        return false;
    }
    if (params.mAvatar.notNull())
    {
        if (!params.mSkinInfo)
        {
            return false;
        }
        // Preserve Q04 atomic wearer cutover while legacy LLVertexBuffer mirrors exist,
        // but never orphan a draw whose LLVertexBuffer has already been retired to nullptr
        // when a sibling attachment on the same wearer temporarily streams or drops LOD.
        if (params.mVertexBuffer.notNull() && !llmeshscene::actorReadyForMeshStore(params.mAvatar.get()))
        {
            return false;
        }
    }
    else if (params.mVertexBuffer.notNull() && params.mSourceFace)
    {
        // A rigid attachment has no mAvatar palette. It still belongs to
        // the wearer's cutover and retains its buffer during admission.
        auto* drawable = params.mSourceFace->getDrawable();
        if (!drawable || !llmeshscene::volumeReadyForMeshStore(drawable->getVOVolume()))
            return false;
    }
    return selectVariant(baseShader, params.mMeshBinding) != nullptr;
}

// S4: Prove that companion variants exist for every pass (surface, shadow, highlight, glow,
// impostor, and stochastic alpha) this face can enter BEFORE genDrawInfo retires its LLVertexBuffer!
bool canDrawFaceInAllPasses(const LLFace& face) noexcept
{
    const auto& b = face.meshBinding();
    if (!b.valid || !llgeometry::meshRuntime() || gCompanions.empty())
    {
        return false;
    }
    auto* drawable = face.getDrawable();
    if (!drawable || !llmeshscene::volumeReadyForMeshStore(drawable->getVOVolume()))
        return false;
    const bool rigged = face.isState(LLFace::RIGGED);
    if (rigged != b.slice.schema.weighted) return false;
    auto hasVar = [&](LLGLSLShader& s) noexcept -> bool
    {
        LLGLSLShader* target = (rigged && s.mRiggedVariant) ? s.mRiggedVariant : &s;
        if (!target || selectVariant(*target, b) == nullptr)
        {
            return false;
        }
        if (target->mStochasticVariant && target->mStochasticVariant->isComplete() &&
            selectVariant(*target->mStochasticVariant, b) == nullptr)
        {
            return false;
        }
        return true;
    };

    // Common depth prepass, highlight, and shadow caster families:
    if (!hasVar(gOcclusionProgram) ||
        !hasVar(gHighlightProgram) ||
        !hasVar(gDeferredShadowProgram) ||
        !hasVar(gDeferredShadowAlphaMaskProgram))
    {
        return false;
    }

    const LLTextureEntry* tep = face.getTextureEntry();
    const auto* gltfMat = tep ? static_cast<const LLFetchedGLTFMaterial*>(tep->getGLTFRenderMaterial()) : nullptr;
    if (gltfMat)
    {
        return hasVar(gDeferredPBROpaqueProgram) &&
               hasVar(gDeferredPBRAlphaProgram) &&
               hasVar(gPBRGlowProgram) &&
               hasVar(gDeferredShadowGLTFAlphaMaskProgram) &&
               hasVar(gDeferredShadowGLTFAlphaBlendProgram);
    }

    const LLMaterial* mat = tep ? tep->getMaterialParams().get() : nullptr;
    if (mat && !mat->isEmpty())
    {
        // Check all 4 alpha permutations of this material's shader mask (rigged offset +SHADER_COUNT).
        const U32 baseOffset = rigged ? LLMaterial::SHADER_COUNT : 0u;
        for (U32 mode : {U32(LLMaterial::DIFFUSE_ALPHA_MODE_NONE),
                         U32(LLMaterial::DIFFUSE_ALPHA_MODE_BLEND),
                         U32(LLMaterial::DIFFUSE_ALPHA_MODE_MASK)})
        {
            const U32 mask = const_cast<LLMaterial*>(mat)->getShaderMask(mode, mode == LLMaterial::DIFFUSE_ALPHA_MODE_BLEND);
            if (mask < LLMaterial::SHADER_COUNT)
            {
                LLGLSLShader& matProg = gDeferredMaterialProgram[baseOffset + mask];
                if (selectVariant(matProg, b) == nullptr)
                {
                    return false;
                }
                if (matProg.mStochasticVariant && matProg.mStochasticVariant->isComplete() &&
                    selectVariant(*matProg.mStochasticVariant, b) == nullptr)
                {
                    return false;
                }
            }
        }
        return hasVar(gDeferredEmissiveProgram);
    }

    if (tep && tep->getBumpmap() != 0)
    {
        if (!hasVar(gDeferredBumpProgram) || !hasVar(gObjectBumpProgram))
        {
            return false;
        }
    }

    return hasVar(gDeferredDiffuseProgram) &&
           hasVar(gDeferredDiffuseAlphaMaskProgram) &&
           hasVar(gDeferredFullbrightProgram) &&
           hasVar(gDeferredFullbrightAlphaMaskProgram) &&
           hasVar(gDeferredFullbrightAlphaMaskAlphaProgram) &&
           hasVar(gDeferredFullbrightShinyProgram) &&
           hasVar(gDeferredAlphaProgram) &&
           hasVar(gDeferredAlphaImpostorProgram) &&
           hasVar(gDeferredEmissiveProgram);
}

// ---------------------------------------------------------------------------
// 5B: Directional Sun Solid Shadow Casters
// ---------------------------------------------------------------------------
bool submitSunSolidBatches(const U32* types, U32 passCount, LLGLSLShader& baseShader)
{
    auto* rt = llgeometry::meshRuntime();
    if (!rt || (!baseShader.mMeshInstancedVariant && !baseShader.mMeshPulledVariant))
    {
        return false;
    }

    auto viewUbo = gCachedView.acquire(*rt, currentNearClip());
    if (!viewUbo)
    {
        return false;
    }

    auto& acc = scratchBatch();
    acc.clear();
    render::mesh_records::BatchKey activeKey{};
    bool hasActive = false;
    bool complete = true;
    LLGLSLShader* activeProgram = &baseShader;

    auto flushRun = [&]() noexcept
    {
        if (hasActive)
        {
            if (!acc.flush(*rt, activeKey, viewUbo, 0u, /*positionsOnly=*/true, /*weighted=*/false))
            {
                complete = false;
            }
            hasActive = false;
        }
    };

    // Keep fallback draws identical to LLRenderPass::pushSunBatches
    constexpr U32 kFallbackLimit = 64;
    LLDrawInfo* fallbackDraws[kFallbackLimit]{};
    U32 fallbackUsed = 0;
    auto flushFallback = [&]()
    {
        if (!fallbackUsed) return;
        if (activeProgram != &baseShader)
        {
            baseShader.bind();
            activeProgram = &baseShader;
        }
        auto* const end = fallbackDraws + fallbackUsed;
        for (auto* it = fallbackDraws; it != end; )
        {
            LLRenderPass::applyModelMatrix(**it);
            it += llgeometry::drawAdjacent(it, end,
                [](const LLDrawInfo&, const LLDrawInfo&) { return true; });
        }
        fallbackUsed = 0;
    };

    for (U32 p = 0; p < passCount; ++p)
    {
        auto* const end = gPipeline.endRenderMap(types[p]);
        for (auto* it = gPipeline.beginRenderMap(types[p]); it != end; ++it)
        {
            LLDrawInfo* item = *it;
            if (!item || !item->mCount) continue;

            if (!item->mAvatar && !item->mSkinInfo && canDraw(*item, baseShader))
            {
                flushFallback();
                const auto& b = item->mMeshBinding;
                LLGLSLShader* chosen = selectVariant(baseShader, b);
                const bool pulled = (chosen == baseShader.mMeshPulledVariant);
                const auto key = makeBatchKey(chosen->mProgramObject, pulled, b, 0u);
                if (hasActive && (key != activeKey || acc.full()))
                {
                    flushRun();
                }
                if (activeProgram != chosen)
                {
                    chosen->bind();
                    activeProgram = chosen;
                }
                activeKey = key;
                hasActive = true;
                acc.push(b, pulled, 0u);
            }
            else if (item->mVertexBuffer)
            {
                flushRun();
                fallbackDraws[fallbackUsed++] = item;
                if (fallbackUsed == kFallbackLimit)
                {
                    flushFallback();
                }
            }
        }
    }

    flushRun();
    flushFallback();
    if (activeProgram != &baseShader)
    {
        baseShader.bind();
    }
    return complete;
}

// ---------------------------------------------------------------------------
// Untextured ranges: Depth Prepass (5C-1), Rigged Sun Shadow, PBR Solid Shadow & Local Solid Shadow
// ---------------------------------------------------------------------------
U32 submitUntexturedRange(LLCullResult::drawinfo_iterator first,
                          LLCullResult::drawinfo_iterator end,
                          LLGLSLShader& baseShader,
                          bool rigged,
                          bool pbrDoubleSidedCheck)
{
    if (first == end || !*first || !canDraw(**first, baseShader))
    {
        return 0;
    }
    auto* rt = llgeometry::meshRuntime();
    if (!rt) return 0;

    auto viewUbo = gCachedView.acquire(*rt, currentNearClip());
    if (!viewUbo) return 0;

    const bool positionsOnly = (&baseShader == &gOcclusionProgram || &baseShader == &gSkinnedOcclusionProgram ||
                                &baseShader == &gDeferredShadowProgram || &baseShader == &gDeferredSkinnedShadowProgram);

    auto& acc = scratchBatch();
    llsurface::Bindings surfaces;
    LLGLSLShader* activeShader = nullptr;
    U32 totalConsumed = 0;

    for (auto cur = first; cur != end && *cur && canDraw(**cur, baseShader); )
    {
        const LLDrawInfo& head = **cur;
        const bool doubleSided = pbrDoubleSidedCheck && head.mGLTFMaterial.notNull() && head.mGLTFMaterial->mDoubleSided;
        LLGLSLShader* chosen = selectVariant(baseShader, head.mMeshBinding);
        const bool pulled = (chosen == baseShader.mMeshPulledVariant);
        const GLuint auxBuf = resolveAuxBuffer(*rt, head.mMeshBinding, positionsOnly, rigged, false);
        const auto headKey = makeBatchKey(chosen->mProgramObject, pulled, head.mMeshBinding, auxBuf, 0, 1u, doubleSided ? 1u : 0u);

        if (activeShader != chosen)
        {
            chosen->bind();
            activeShader = chosen;
            surfaces.invalidate();
        }
        if (rigged && !surfaces.skin(*chosen, head.mAvatar, head.mSkinInfo))
        {
            break;
        }

        LLGLDisable cullDisable(doubleSided ? GL_CULL_FACE : 0);
        acc.clear();

        U32 subConsumed = 0;
        auto it = cur;
        for (; it != end && !acc.full(); ++it)
        {
            const LLDrawInfo* item = *it;
            if (!item || !canDraw(*item, baseShader)) break;
            if (rigged && !samePose(head, *item))
            {
                break;
            }
            const bool itemDoubleSided = pbrDoubleSidedCheck && item->mGLTFMaterial.notNull() && item->mGLTFMaterial->mDoubleSided;
            if (itemDoubleSided != doubleSided) break;
            LLGLSLShader* itemVariant = selectVariant(baseShader, item->mMeshBinding);
            const bool itemPulled = (itemVariant == baseShader.mMeshPulledVariant);
            const GLuint itemAux = resolveAuxBuffer(*rt, item->mMeshBinding, positionsOnly, rigged, false);
            const auto itemKey = makeBatchKey(itemVariant->mProgramObject, itemPulled, item->mMeshBinding, itemAux, 0, 1u, itemDoubleSided ? 1u : 0u);
            if (itemKey != headKey) break;

            acc.push(item->mMeshBinding, itemPulled, 0u);
            ++subConsumed;
        }

        if (!acc.flush(*rt, headKey, viewUbo, auxBuf, positionsOnly, rigged))
        {
            break;
        }
        totalConsumed += subConsumed;
        cur = it;
    }

    if (activeShader)
    {
        baseShader.bind();
    }
    return totalConsumed;
}

// ---------------------------------------------------------------------------
// Simple, Fullbright, Shiny, Glow, Alpha-Mask & Shadow-Mask Ranges
// Preserves exact CompareBatchBreaker / pre-batching draw sequence (codex_area5_decals §1).
// ---------------------------------------------------------------------------
U32 submitSimpleOrMaskRange(LLCullResult::drawinfo_iterator first,
                            LLCullResult::drawinfo_iterator end,
                            LLGLSLShader& baseShader,
                            bool rigged,
                            bool batchTextures,
                            bool hasMinimumAlpha,
                            bool isFullbrightShiny,
                            bool isShadowMask,
                            S32 sunUp,
                            F32 shadowTargetWidth,
                            F32 shadowSolidAlpha)
{
    if (first == end || !*first || !canDraw(**first, baseShader))
    {
        return 0;
    }
    auto* rt = llgeometry::meshRuntime();
    if (!rt) return 0;

    auto viewUbo = gCachedView.acquire(*rt, currentNearClip());
    if (!viewUbo) return 0;

    auto& acc = scratchBatch();
    llsurface::Bindings surfaces;
    LLGLSLShader* activeShader = nullptr;
    F32 lastCutoff = -1.f;
    U32 totalConsumed = 0;

    for (auto cur = first; cur != end && *cur && canDraw(**cur, baseShader); )
    {
        const LLDrawInfo& head = **cur;
        const F32 cutoff = hasMinimumAlpha ? head.mAlphaMaskCutoff : 0.f;
        LLGLSLShader* chosen = selectVariant(baseShader, head.mMeshBinding);
        const bool pulled = (chosen == baseShader.mMeshPulledVariant);
        const GLuint auxBuf = resolveAuxBuffer(*rt, head.mMeshBinding, /*positionsOnly=*/false, rigged, false);
        const S32 maxSlots = batchTextures ? std::clamp<S32>(chosen->mFeatures.mIndexedTextureChannels, 1, 4) : 1;

        if (activeShader != chosen)
        {
            chosen->bind();
            activeShader = chosen;
            surfaces.invalidate();
            lastCutoff = -1.f;
            if (isFullbrightShiny)
            {
                syncFullbrightShinyState(*chosen);
            }
            if (isShadowMask)
            {
                chosen->uniform1i(LLShaderMgr::SUN_UP_FACTOR, sunUp);
                chosen->uniform1f(LLShaderMgr::DEFERRED_SHADOW_TARGET_WIDTH, shadowTargetWidth);
                if (chosen->getUniformLocation(LLShaderMgr::DEFERRED_SHADOW_SOLID_ALPHA) >= 0)
                {
                    chosen->uniform1f(LLShaderMgr::DEFERRED_SHADOW_SOLID_ALPHA, shadowSolidAlpha);
                }
            }
        }
        if (hasMinimumAlpha && cutoff != lastCutoff)
        {
            chosen->setMinimumAlpha(cutoff);
            lastCutoff = cutoff;
        }
        if (rigged && !surfaces.skin(*chosen, head.mAvatar, head.mSkinInfo))
        {
            break;
        }

        // Dynamically pack up to maxSlots textures across adjacent draws in exact draw order!
        std::array<LLViewerTexture*, 4> boundSlots{nullptr, nullptr, nullptr, nullptr};
        S32 usedSlotCount = 0;
        std::uint32_t usedSlotMask = 0u;

        auto resolveTexSlot = [&](const LLDrawInfo& item, std::uint8_t& outSlot) -> bool
        {
            LLViewerTexture* tex = item.mTexture.get();
            if (item.mTextureList.size() > 1)
            {
                return false;
            }
            if (!tex)
            {
                if (usedSlotCount == 0)
                {
                    gGL.getTexUnit(0)->unbindFast(LLTexUnit::TT_TEXTURE);
                    usedSlotCount = 1;
                    usedSlotMask = 1u;
                    outSlot = 0;
                    return true;
                }
                if (boundSlots[0] == nullptr && usedSlotCount == 1)
                {
                    outSlot = 0;
                    return true;
                }
                return false;
            }
            for (S32 s = 0; s < usedSlotCount; ++s)
            {
                if (boundSlots[s] == tex)
                {
                    outSlot = static_cast<std::uint8_t>(s);
                    return true;
                }
            }
            if (usedSlotCount >= maxSlots || (usedSlotCount > 0 && boundSlots[0] == nullptr))
            {
                return false;
            }
            const S32 s = usedSlotCount++;
            boundSlots[s] = tex;
            usedSlotMask |= (1u << s);
            gGL.getTexUnit(s)->bindFast(tex);
            outSlot = static_cast<std::uint8_t>(s);
            return true;
        };

        const auto headKeyBase = makeBatchKey(chosen->mProgramObject, pulled, head.mMeshBinding, auxBuf);
        acc.clear();

        U32 subConsumed = 0;
        auto it = cur;
        for (; it != end && !acc.full(); ++it)
        {
            const LLDrawInfo* item = *it;
            if (!item || !canDraw(*item, baseShader)) break;
            if (hasMinimumAlpha && item->mAlphaMaskCutoff != cutoff) break;
            if (rigged && !samePose(head, *item))
            {
                break;
            }
            LLGLSLShader* itemVariant = selectVariant(baseShader, item->mMeshBinding);
            const bool itemPulled = (itemVariant == baseShader.mMeshPulledVariant);
            const GLuint itemAux = resolveAuxBuffer(*rt, item->mMeshBinding, /*positionsOnly=*/false, rigged, false);
            const auto itemKeyBase = makeBatchKey(itemVariant->mProgramObject, itemPulled, item->mMeshBinding, itemAux);
            if (itemKeyBase != headKeyBase) break;

            std::uint8_t texSlot = 0;
            if (!resolveTexSlot(*item, texSlot))
            {
                break;
            }

            acc.push(item->mMeshBinding, itemPulled, texSlot);
            ++subConsumed;
        }

        if (subConsumed == 0)
        {
            break; // legacy multi-texture DrawInfo fallback
        }
        auto finalKey = headKeyBase;
        finalKey.usedSlotMask = usedSlotMask ? usedSlotMask : 1u;
        if (!acc.flush(*rt, finalKey, viewUbo, auxBuf, /*positionsOnly=*/false, rigged))
        {
            break;
        }
        totalConsumed += subConsumed;
        cur = it;
    }

    if (activeShader)
    {
        baseShader.bind();
    }
    return totalConsumed;
}

// ---------------------------------------------------------------------------
// PBR Opaque, PBR Alpha-Mask, PBR Glow & PBR Shadow-Mask Ranges
// ---------------------------------------------------------------------------
U32 submitPbrRange(LLCullResult::drawinfo_iterator first,
                   LLCullResult::drawinfo_iterator end,
                   LLGLSLShader& baseShader,
                   bool rigged,
                   bool isGlowPass,
                   bool isShadowMask,
                   S32 sunUp,
                   F32 shadowTargetWidth)
{
    if (first == end || !*first || !canDraw(**first, baseShader) || !(**first).mGLTFMaterial)
    {
        return 0;
    }
    auto* rt = llgeometry::meshRuntime();
    if (!rt) return 0;

    auto viewUbo = gCachedView.acquire(*rt, currentNearClip());
    if (!viewUbo) return 0;

    auto& acc = scratchBatch();
    llsurface::Bindings surfaces;
    LLGLSLShader* activeShader = nullptr;
    U32 totalConsumed = 0;

    for (auto cur = first; cur != end && *cur && canDraw(**cur, baseShader) && (**cur).mGLTFMaterial; )
    {
        const LLDrawInfo& head = **cur;
        const auto& headMat = *head.mGLTFMaterial;
        LLGLSLShader* chosen = selectVariant(baseShader, head.mMeshBinding);
        const bool pulled = (chosen == baseShader.mMeshPulledVariant);
        const GLuint auxBuf = resolveAuxBuffer(*rt, head.mMeshBinding, /*positionsOnly=*/false, rigged, false);
        const bool doubleSided = headMat.mDoubleSided;

        if (activeShader != chosen)
        {
            chosen->bind();
            activeShader = chosen;
            surfaces.invalidate();
            if (isShadowMask)
            {
                chosen->uniform1i(LLShaderMgr::SUN_UP_FACTOR, sunUp);
                chosen->uniform1f(LLShaderMgr::DEFERRED_SHADOW_TARGET_WIDTH, shadowTargetWidth);
            }
        }

        if (rigged && !surfaces.skin(*chosen, head.mAvatar, head.mSkinInfo))
        {
            break;
        }

        if (isGlowPass || isShadowMask)
        {
            const_cast<LLFetchedGLTFMaterial*>(head.mGLTFMaterial.get())->bind(head.mTexture);
        }
        else
        {
            surfaces.pbr(*chosen, headMat, head.mTexture);
        }

        LLGLDisable cullDisable(doubleSided ? GL_CULL_FACE : 0);
        const auto headKey = makeBatchKey(chosen->mProgramObject, pulled, head.mMeshBinding, auxBuf, 0, 1u, doubleSided ? 1u : 0u);
        acc.clear();

        auto samePbrFragmentState = [&](const LLDrawInfo& item) noexcept -> bool
        {
            if (!item.mGLTFMaterial) return false;
            if (item.mGLTFMaterial == head.mGLTFMaterial && item.mTexture == head.mTexture)
            {
                return true;
            }
            const auto& m = *item.mGLTFMaterial;
            auto* headBase = head.mTexture ? head.mTexture.get() : headMat.mBaseColorTexture.get();
            auto* itemBase = item.mTexture ? item.mTexture.get() : m.mBaseColorTexture.get();
            auto* headEmis = head.mTexture ? head.mTexture.get() : headMat.mEmissiveTexture.get();
            auto* itemEmis = item.mTexture ? item.mTexture.get() : m.mEmissiveTexture.get();
            return m.mDoubleSided == headMat.mDoubleSided &&
                   m.mAlphaMode == headMat.mAlphaMode &&
                   m.mAlphaCutoff == headMat.mAlphaCutoff &&
                   m.mRoughnessFactor == headMat.mRoughnessFactor &&
                   m.mMetallicFactor == headMat.mMetallicFactor &&
                   m.mEmissiveColor == headMat.mEmissiveColor &&
                   itemBase == headBase &&
                   itemEmis == headEmis &&
                   m.mNormalTexture == headMat.mNormalTexture &&
                   m.mMetallicRoughnessTexture == headMat.mMetallicRoughnessTexture;
        };

        U32 subConsumed = 0;
        auto it = cur;
        for (; it != end && !acc.full(); ++it)
        {
            const LLDrawInfo* item = *it;
            if (!item || !canDraw(*item, baseShader) || !samePbrFragmentState(*item)) break;
            if (rigged && !samePose(head, *item))
            {
                break;
            }
            LLGLSLShader* itemVariant = selectVariant(baseShader, item->mMeshBinding);
            const bool itemPulled = (itemVariant == baseShader.mMeshPulledVariant);
            const GLuint itemAux = resolveAuxBuffer(*rt, item->mMeshBinding, /*positionsOnly=*/false, rigged, false);
            const auto itemKey = makeBatchKey(itemVariant->mProgramObject, itemPulled, item->mMeshBinding, itemAux, 0, 1u, doubleSided ? 1u : 0u);
            if (itemKey != headKey) break;

            acc.push(item->mMeshBinding, itemPulled, 0u);
            ++subConsumed;
        }

        if (!acc.flush(*rt, headKey, viewUbo, auxBuf, /*positionsOnly=*/false, rigged))
        {
            break;
        }
        totalConsumed += subConsumed;
        cur = it;
    }

    if (activeShader)
    {
        baseShader.bind();
    }
    return totalConsumed;
}

// ---------------------------------------------------------------------------
// Shadow PASS_ALPHA Single / Caster (directional blended shadow + local tint transmission)
// ---------------------------------------------------------------------------
bool submitShadowAlphaSingle(LLDrawInfo& params,
                             LLGLSLShader& baseShader,
                             bool rigged,
                             bool isPbr,
                             S32 sunUp,
                             F32 shadowTargetWidth,
                             F32 minimumAlpha,
                             F32 solidAlpha)
{
    if (!canDraw(params, baseShader))
    {
        return false;
    }
    auto* rt = llgeometry::meshRuntime();
    if (!rt) return false;

    auto viewUbo = gCachedView.acquire(*rt, currentNearClip());
    if (!viewUbo) return false;

    LLGLSLShader* chosen = selectVariant(baseShader, params.mMeshBinding);
    const bool pulled = (chosen == baseShader.mMeshPulledVariant);
    const GLuint auxBuf = resolveAuxBuffer(*rt, params.mMeshBinding, /*positionsOnly=*/false, rigged, false);
    const bool doubleSided = isPbr && params.mGLTFMaterial.notNull() && params.mGLTFMaterial->mDoubleSided;

    chosen->bind();
    chosen->uniform1i(LLShaderMgr::SUN_UP_FACTOR, sunUp);
    chosen->uniform1f(LLShaderMgr::DEFERRED_SHADOW_TARGET_WIDTH, shadowTargetWidth);
    chosen->setMinimumAlpha(minimumAlpha);
    if (!isPbr && chosen->getUniformLocation(LLShaderMgr::DEFERRED_SHADOW_SOLID_ALPHA) >= 0)
    {
        chosen->uniform1f(LLShaderMgr::DEFERRED_SHADOW_SOLID_ALPHA, solidAlpha);
    }

    llsurface::Bindings surfaces;
    if (rigged && !surfaces.skin(*chosen, params.mAvatar, params.mSkinInfo))
    {
        baseShader.bind();
        return false;
    }

    LLGLDisable cullDisable(doubleSided ? GL_CULL_FACE : 0);
    if (isPbr && params.mGLTFMaterial.notNull())
    {
        params.mGLTFMaterial->bind(params.mTexture);
    }
    else if (params.mTexture.notNull())
    {
        gGL.getTexUnit(0)->bindFast(params.mTexture);
    }
    else
    {
        gGL.getTexUnit(0)->unbindFast(LLTexUnit::TT_TEXTURE);
    }

    auto& acc = scratchBatch();
    acc.clear();
    acc.push(params.mMeshBinding, pulled, 0u);
    const auto key = makeBatchKey(chosen->mProgramObject, pulled, params.mMeshBinding, auxBuf, 0, 1u, doubleSided ? 1u : 0u);
    const bool ok = acc.flush(*rt, key, viewUbo, auxBuf, /*positionsOnly=*/false, rigged);
    baseShader.bind();
    return ok;
}

// ---------------------------------------------------------------------------
// Legacy 12-pass Blinn-Phong Materials (5C-1, 5C-2)
// ---------------------------------------------------------------------------
U32 submitLegacyMaterialRange(LLCullResult::drawinfo_iterator first,
                              LLCullResult::drawinfo_iterator end,
                              LLGLSLShader& baseShader,
                              bool rigged)
{
    if (first == end || !*first || !canDraw(**first, baseShader))
    {
        return 0;
    }
    auto* rt = llgeometry::meshRuntime();
    if (!rt) return 0;

    auto viewUbo = gCachedView.acquire(*rt, currentNearClip());
    if (!viewUbo) return 0;

    auto& acc = scratchBatch();
    llsurface::Bindings surfaces;
    LLGLSLShader* activeShader = nullptr;
    GLint intensityLoc = -1, brightnessLoc = -1, minAlphaLoc = -1, specularLoc = -1;
    GLint diffuseChannel = -1, specChannel = -1, normChannel = -1;
    U32 totalConsumed = 0;

    for (auto cur = first; cur != end && *cur && canDraw(**cur, baseShader); )
    {
        const LLDrawInfo& head = **cur;
        LLGLSLShader* chosen = selectVariant(baseShader, head.mMeshBinding);
        const bool pulled = (chosen == baseShader.mMeshPulledVariant);
        const GLuint auxBuf = resolveAuxBuffer(*rt, head.mMeshBinding, /*positionsOnly=*/false, rigged, false);

        if (activeShader != chosen)
        {
            gPipeline.bindDeferredShaderFast(*chosen);
            activeShader = chosen;
            surfaces.invalidate();
            intensityLoc = chosen->getUniformLocation(LLShaderMgr::ENVIRONMENT_INTENSITY);
            brightnessLoc = chosen->getUniformLocation(LLShaderMgr::EMISSIVE_BRIGHTNESS);
            minAlphaLoc = chosen->getUniformLocation(LLShaderMgr::MINIMUM_ALPHA);
            specularLoc = chosen->getUniformLocation(LLShaderMgr::SPECULAR_COLOR);
            diffuseChannel = chosen->enableTexture(LLShaderMgr::DIFFUSE_MAP);
            specChannel = chosen->enableTexture(LLShaderMgr::SPECULAR_MAP);
            normChannel = chosen->enableTexture(LLShaderMgr::BUMP_MAP);
        }

        if (rigged && !surfaces.skin(*chosen, head.mAvatar, head.mSkinInfo))
        {
            break;
        }

        if (specularLoc > -1) glUniform4fv(specularLoc, 1, head.mSpecColor.mV);
        if (intensityLoc > -1) glUniform1f(intensityLoc, head.mEnvIntensity);
        if (minAlphaLoc > -1) glUniform1f(minAlphaLoc, head.mAlphaMaskCutoff);
        if (brightnessLoc > -1) glUniform1f(brightnessLoc, head.mFullbright ? 1.f : 0.f);

        if (normChannel > -1 && head.mNormalMap.notNull())
        {
            gGL.getTexUnit(normChannel)->bindFast(head.mNormalMap);
        }
        if (specChannel > -1 && head.mSpecularMap.notNull())
        {
            gGL.getTexUnit(specChannel)->bindFast(head.mSpecularMap);
        }
        if (diffuseChannel > -1)
        {
            if (head.mTexture.notNull()) gGL.getTexUnit(diffuseChannel)->bindFast(head.mTexture);
            else gGL.getTexUnit(diffuseChannel)->unbindFast(LLTexUnit::TT_TEXTURE);
        }

        const auto headKey = makeBatchKey(chosen->mProgramObject, pulled, head.mMeshBinding, auxBuf);
        acc.clear();

        U32 subConsumed = 0;
        auto it = cur;
        for (; it != end && !acc.full(); ++it)
        {
            const LLDrawInfo* item = *it;
            if (!item || !canDraw(*item, baseShader)) break;
            if (item->mTexture != head.mTexture ||
                item->mNormalMap != head.mNormalMap ||
                item->mSpecularMap != head.mSpecularMap ||
                item->mSpecColor != head.mSpecColor ||
                item->mEnvIntensity != head.mEnvIntensity ||
                item->mAlphaMaskCutoff != head.mAlphaMaskCutoff ||
                item->mFullbright != head.mFullbright)
            {
                break;
            }
            if (rigged && !samePose(head, *item))
            {
                break;
            }
            LLGLSLShader* itemVariant = selectVariant(baseShader, item->mMeshBinding);
            const bool itemPulled = (itemVariant == baseShader.mMeshPulledVariant);
            const GLuint itemAux = resolveAuxBuffer(*rt, item->mMeshBinding, /*positionsOnly=*/false, rigged, false);
            if (makeBatchKey(itemVariant->mProgramObject, itemPulled, item->mMeshBinding, itemAux) != headKey)
            {
                break;
            }

            acc.push(item->mMeshBinding, itemPulled, 0u);
            ++subConsumed;
        }

        if (!acc.flush(*rt, headKey, viewUbo, auxBuf, /*positionsOnly=*/false, rigged))
        {
            break;
        }
        totalConsumed += subConsumed;
        cur = it;
    }

    if (activeShader)
    {
        gPipeline.bindDeferredShaderFast(baseShader);
    }
    return totalConsumed;
}

// ---------------------------------------------------------------------------
// Legacy Bump (G-buffer PASS_BUMP and post-deferred PASS_POST_BUMP with PrivateUV)
// ---------------------------------------------------------------------------
U32 submitBumpDeferredRange(LLCullResult::drawinfo_iterator first,
                            LLCullResult::drawinfo_iterator end,
                            LLGLSLShader& baseShader,
                            bool rigged,
                            S32 diffuseChannel,
                            S32 bumpChannel)
{
    if (first == end || !*first || !canDraw(**first, baseShader))
    {
        return 0;
    }
    auto* rt = llgeometry::meshRuntime();
    if (!rt) return 0;

    auto viewUbo = gCachedView.acquire(*rt, currentNearClip());
    if (!viewUbo) return 0;

    auto& acc = scratchBatch();
    llsurface::Bindings surfaces;
    LLGLSLShader* activeShader = nullptr;
    F32 lastCutoff = -1.f;
    U32 totalConsumed = 0;

    for (auto cur = first; cur != end && *cur && canDraw(**cur, baseShader); )
    {
        const LLDrawInfo& head = **cur;
        LLGLSLShader* chosen = selectVariant(baseShader, head.mMeshBinding);
        const bool pulled = (chosen == baseShader.mMeshPulledVariant);
        const GLuint auxBuf = resolveAuxBuffer(*rt, head.mMeshBinding, /*positionsOnly=*/false, rigged, false);

        if (activeShader != chosen)
        {
            chosen->bind();
            activeShader = chosen;
            surfaces.invalidate();
            lastCutoff = -1.f;
            chosen->enableTexture(LLViewerShaderMgr::DIFFUSE_MAP);
            chosen->enableTexture(LLViewerShaderMgr::BUMP_MAP);
        }
        if (head.mAlphaMaskCutoff != lastCutoff)
        {
            chosen->setMinimumAlpha(head.mAlphaMaskCutoff);
            lastCutoff = head.mAlphaMaskCutoff;
        }
        if (rigged && !surfaces.skin(*chosen, head.mAvatar, head.mSkinInfo))
        {
            break;
        }

        LLDrawPoolBump::bindBumpMap(const_cast<LLDrawInfo&>(head), bumpChannel);
        if (diffuseChannel > -1)
        {
            if (head.mTexture.notNull()) gGL.getTexUnit(diffuseChannel)->bindFast(head.mTexture);
            else gGL.getTexUnit(diffuseChannel)->unbind(LLTexUnit::TT_TEXTURE);
        }

        const auto headKey = makeBatchKey(chosen->mProgramObject, pulled, head.mMeshBinding, auxBuf);
        acc.clear();

        U32 subConsumed = 0;
        auto it = cur;
        for (; it != end && !acc.full(); ++it)
        {
            const LLDrawInfo* item = *it;
            if (!item || !canDraw(*item, baseShader)) break;
            if (item->mTexture != head.mTexture || item->mBump != head.mBump || item->mAlphaMaskCutoff != head.mAlphaMaskCutoff)
            {
                break;
            }
            if (rigged && !samePose(head, *item))
            {
                break;
            }
            LLGLSLShader* itemVariant = selectVariant(baseShader, item->mMeshBinding);
            const bool itemPulled = (itemVariant == baseShader.mMeshPulledVariant);
            const GLuint itemAux = resolveAuxBuffer(*rt, item->mMeshBinding, /*positionsOnly=*/false, rigged, false);
            if (makeBatchKey(itemVariant->mProgramObject, itemPulled, item->mMeshBinding, itemAux) != headKey)
            {
                break;
            }
            acc.push(item->mMeshBinding, itemPulled, 0u);
            ++subConsumed;
        }

        if (!acc.flush(*rt, headKey, viewUbo, auxBuf, /*positionsOnly=*/false, rigged))
        {
            break;
        }
        totalConsumed += subConsumed;
        cur = it;
    }

    if (activeShader)
    {
        baseShader.bind();
    }
    return totalConsumed;
}

U32 submitPostBumpRange(LLCullResult::drawinfo_iterator first,
                        LLCullResult::drawinfo_iterator end,
                        LLGLSLShader& baseShader,
                        bool rigged)
{
    if (first == end || !*first || !canDraw(**first, baseShader))
    {
        return 0;
    }
    auto* rt = llgeometry::meshRuntime();
    if (!rt) return 0;

    auto viewUbo = gCachedView.acquire(*rt, currentNearClip());
    if (!viewUbo) return 0;

    static constexpr std::uint8_t kWhiteTint[4]{255, 255, 255, 255};
    auto& acc = scratchBatch();
    llsurface::Bindings surfaces;
    LLGLSLShader* activeShader = nullptr;
    U32 totalConsumed = 0;

    for (auto cur = first; cur != end && *cur && canDraw(**cur, baseShader); )
    {
        LLDrawInfo& head = **cur;
        if (!LLDrawPoolBump::bindBumpMap(head))
        {
            ++cur;
            ++totalConsumed;
            continue;
        }

        LLGLSLShader* chosen = selectVariant(baseShader, head.mMeshBinding);
        const bool pulled = (chosen == baseShader.mMeshPulledVariant);
        const GLuint auxBuf = resolveAuxBuffer(*rt, head.mMeshBinding, /*positionsOnly=*/false, rigged, /*isPostBump=*/true);

        if (activeShader != chosen)
        {
            chosen->bind();
            activeShader = chosen;
            surfaces.invalidate();
            gGL.diffuseColor4f(1.f, 1.f, 1.f, 1.f);
        }
        if (rigged && !surfaces.skin(*chosen, head.mAvatar, head.mSkinInfo))
        {
            break;
        }

        const auto headKey = makeBatchKey(chosen->mProgramObject, pulled, head.mMeshBinding, auxBuf);
        acc.clear();

        U32 subConsumed = 0;
        auto it = cur;
        for (; it != end && !acc.full(); ++it)
        {
            const LLDrawInfo* item = *it;
            if (!item || !canDraw(*item, baseShader)) break;
            if (item->mTexture != head.mTexture || item->mBump != head.mBump) break;
            if (rigged && !samePose(head, *item))
            {
                break;
            }
            LLGLSLShader* itemVariant = selectVariant(baseShader, item->mMeshBinding);
            const bool itemPulled = (itemVariant == baseShader.mMeshPulledVariant);
            const GLuint itemAux = resolveAuxBuffer(*rt, item->mMeshBinding, /*positionsOnly=*/false, rigged, /*isPostBump=*/true);
            if (makeBatchKey(itemVariant->mProgramObject, itemPulled, item->mMeshBinding, itemAux) != headKey)
            {
                break;
            }
            acc.push(item->mMeshBinding, itemPulled, 0u, 0u, 0u, kWhiteTint);
            ++subConsumed;
        }

        if (!acc.flush(*rt, headKey, viewUbo, auxBuf, /*positionsOnly=*/false, rigged))
        {
            break;
        }
        totalConsumed += subConsumed;
        cur = it;
    }

    if (activeShader)
    {
        baseShader.bind();
    }
    return totalConsumed;
}

// ---------------------------------------------------------------------------
// Forward & Stochastic Alpha + Alpha Emissives (5C-1, 5C-2, H17, H19, H21)
// ---------------------------------------------------------------------------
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
                     bool& ioAlphaOnlyLightBound)
{
    if (first == end || first->isNull()) return 0;
    const LLDrawInfo& head = **first;
    if (!canDraw(head, targetBaseShader))
    {
        return 0;
    }
    auto* rt = llgeometry::meshRuntime();
    if (!rt) return 0;

    const bool customBlend = head.mBlendFuncSrc != LLRender::BF_SOURCE_ALPHA ||
                             head.mBlendFuncDst != LLRender::BF_ONE_MINUS_SOURCE_ALPHA;
    const bool zeroMinAlpha = !LLPipeline::sImpostorRender &&
                              head.mBlendFuncDst != LLRender::BF_SOURCE_ALPHA &&
                              head.mBlendFuncSrc != LLRender::BF_SOURCE_ALPHA;

    auto viewUbo = gCachedView.acquire(*rt, currentNearClip());
    if (!viewUbo) return 0;

    LLGLSLShader* variantShader = selectVariant(targetBaseShader, head.mMeshBinding);
    if (!variantShader) return 0;
    const bool pulled = (variantShader == targetBaseShader.mMeshPulledVariant);
    LLGLSLShader* activeShader = motionCollecting ? gPipeline.mAlphaSTMotion.opacity(variantShader) : variantShader;
    if (!activeShader || !activeShader->isComplete()) return 0;

    if (ioCurrentShader != activeShader)
    {
        if (alphaOnlyPass && activeShader->mCanBindFast)
        {
            activeShader->bind();
            ioAlphaOnlyLightBound = false;
        }
        else
        {
            gPipeline.bindDeferredShaderFast(*activeShader);
            ioAlphaOnlyLightBound = true;
        }
        ioCurrentShader = activeShader;
        if (depthSeedPass)
        {
            bindStochasticMaskTexture(*activeShader, stochasticMasksTex);
        }
        if (head.mFullbright && !head.mGLTFMaterial)
        {
            const S32 expCh = activeShader->enableTexture(LLShaderMgr::EXPOSURE_MAP);
            if (expCh > -1)
            {
                gGL.getTexUnit(expCh)->bind(&gPipeline.mExposureMap);
            }
        }
    }

    if (alphaOnlyPass && head.mMaterial && !head.mGLTFMaterial && !ioAlphaOnlyLightBound && alphaOnlyMaterialCanGlare(head))
    {
        gPipeline.bindDeferredShaderFast(*activeShader);
        ioAlphaOnlyLightBound = true;
        if (depthSeedPass)
        {
            bindStochasticMaskTexture(*activeShader, stochasticMasksTex);
        }
    }

    llsurface::Bindings surfaces;
    if (rigged && !surfaces.skin(*activeShader, head.mAvatar, head.mSkinInfo))
    {
        return 0; // let the caller handle the unsubmitted draw
    }

    const bool isPbrBlend = head.mGLTFMaterial.notNull() && head.mGLTFMaterial->mAlphaMode == LLGLTFMaterial::ALPHA_MODE_BLEND;
    const bool doubleSided = isPbrBlend && head.mGLTFMaterial->mDoubleSided;
    LLGLDisable cullDisable(doubleSided ? GL_CULL_FACE : 0);

    std::array<LLViewerTexture*, 4> boundSlots{nullptr, nullptr, nullptr, nullptr};
    S32 usedSlotCount = 0;
    std::uint32_t usedSlotMask = 1u;
    const S32 maxIndexedSlots = (!isPbrBlend && !head.mMaterial)
        ? std::clamp<S32>(activeShader->mFeatures.mIndexedTextureChannels, 1, 4)
        : 1;

    if (isPbrBlend)
    {
        surfaces.pbr(*activeShader, *head.mGLTFMaterial, head.mTexture);
    }
    else
    {
        LLVector4 specColor(1.f, 1.f, 1.f, 1.f);
        F32 envIntensity = 0.f;
        F32 brightness = 1.f;
        if (head.mMaterial)
        {
            specColor = head.mSpecColor;
            envIntensity = head.mEnvIntensity;
            brightness = head.mFullbright ? 1.f : 0.f;
        }
        activeShader->uniform4f(LLShaderMgr::SPECULAR_COLOR,
                                specColor.mV[VRED], specColor.mV[VGREEN], specColor.mV[VBLUE], specColor.mV[VALPHA]);
        activeShader->uniform1f(LLShaderMgr::ENVIRONMENT_INTENSITY, envIntensity);
        activeShader->uniform1f(LLShaderMgr::EMISSIVE_BRIGHTNESS, brightness);

        if (head.mMaterial)
        {
            if (head.mTexture.notNull()) activeShader->bindTexture(LLShaderMgr::DIFFUSE_MAP, head.mTexture);
            else gGL.getTexUnit(0)->unbindFast(LLTexUnit::TT_TEXTURE);
            if (!alphaOnlyPass || alphaOnlyMaterialCanGlare(head))
            {
                if (head.mNormalMap.notNull()) activeShader->bindTexture(LLShaderMgr::BUMP_MAP, head.mNormalMap);
                if (head.mSpecularMap.notNull()) activeShader->bindTexture(LLShaderMgr::SPECULAR_MAP, head.mSpecularMap);
            }
        }
    }

    if (stochasticPass)
    {
        setStochasticPolygonOffset(stochasticBaseUnits, head.mStochasticRank, ioStochasticOffsetRank);
        if (depthSeedPass)
        {
            setStochasticCoverageSeed(*activeShader, head.mStochasticSeed);
        }
    }
    if (zeroMinAlpha)
    {
        activeShader->setMinimumAlpha(0.f);
    }

    auto resolvePlainAlphaSlot = [&](const LLDrawInfo& item, std::uint8_t& outSlot) -> bool
    {
        if (isPbrBlend || item.mMaterial)
        {
            outSlot = 0;
            return true;
        }
        if (item.mTextureList.size() > 1) return false;
        LLViewerTexture* tex = item.mTexture.get();
        if (!tex)
        {
            if (usedSlotCount == 0)
            {
                gGL.getTexUnit(0)->unbindFast(LLTexUnit::TT_TEXTURE);
                usedSlotCount = 1;
                usedSlotMask = 1u;
                outSlot = 0;
                return true;
            }
            return usedSlotCount == 1 && boundSlots[0] == nullptr && ((outSlot = 0), true);
        }
        for (S32 s = 0; s < usedSlotCount; ++s)
        {
            if (boundSlots[s] == tex)
            {
                outSlot = static_cast<std::uint8_t>(s);
                return true;
            }
        }
        if (usedSlotCount >= maxIndexedSlots || (usedSlotCount > 0 && boundSlots[0] == nullptr))
        {
            return false;
        }
        const S32 s = usedSlotCount++;
        boundSlots[s] = tex;
        if (s == 0) usedSlotMask = 1u;
        else usedSlotMask |= (1u << s);
        gGL.getTexUnit(s)->bindFast(tex);
        outSlot = static_cast<std::uint8_t>(s);
        return true;
    };

    const GLuint auxBuf = resolveAuxBuffer(*rt, head.mMeshBinding, /*positionsOnly=*/false, rigged, false);
    const auto headKeyBase = makeBatchKey(activeShader->mProgramObject,
                                          pulled,
                                          head.mMeshBinding,
                                          auxBuf,
                                          head.mStochasticRank,
                                          1u,
                                          doubleSided ? 1u : 0u);

    auto& acc = scratchBatch();
    acc.clear();
    const U32 maxRun = motionCollecting ? 32u : (customBlend ? 1u : 64u);
    const bool headHasEmissive = head.mHasGlow || head.mMeshBinding.glow[3] > 0 ||
        (head.mVertexBuffer && head.mVertexBuffer->hasDataType(LLVertexBuffer::TYPE_EMISSIVE));

    U32 consumed = 0;
    for (auto it = first; it != end && consumed < maxRun; ++it)
    {
        if (it->isNull()) break;
        const LLDrawInfo& item = **it;
        if (bool(item.mAvatar) != rigged) break;
        if (!canDraw(item, targetBaseShader)) break;
        if (consumed > 0)
        {
            const bool itemHasEmissive = item.mHasGlow || item.mMeshBinding.glow[3] > 0 ||
                (item.mVertexBuffer && item.mVertexBuffer->hasDataType(LLVertexBuffer::TYPE_EMISSIVE));
            if (headHasEmissive || itemHasEmissive) break;
            if (item.mBlendFuncSrc != head.mBlendFuncSrc ||
                item.mBlendFuncDst != head.mBlendFuncDst ||
                item.mFullbright != head.mFullbright ||
                item.mShaderMask != head.mShaderMask ||
                item.mStochasticRank != head.mStochasticRank ||
                (depthSeedPass && item.mStochasticSeed != head.mStochasticSeed) ||
                item.mGLTFMaterial != head.mGLTFMaterial ||
                item.mMaterial != head.mMaterial)
            {
                break;
            }
            if (head.mGLTFMaterial && item.mTexture != head.mTexture) break;
            if (head.mMaterial &&
                (item.mTexture != head.mTexture ||
                 item.mNormalMap != head.mNormalMap ||
                 item.mSpecularMap != head.mSpecularMap ||
                 item.mEnvIntensity != head.mEnvIntensity ||
                 item.mAlphaMaskCutoff != head.mAlphaMaskCutoff ||
                 item.mDiffuseAlphaMode != head.mDiffuseAlphaMode ||
                 item.mSpecColor != head.mSpecColor))
            {
                break;
            }
            if (rigged && !samePose(head, item))
            {
                break;
            }
            LLGLSLShader* itemVar = selectVariant(targetBaseShader, item.mMeshBinding);
            const bool itemPulled = (itemVar == targetBaseShader.mMeshPulledVariant);
            LLGLSLShader* itemAct = motionCollecting ? gPipeline.mAlphaSTMotion.opacity(itemVar) : itemVar;
            const GLuint itemAux = resolveAuxBuffer(*rt, item.mMeshBinding, /*positionsOnly=*/false, rigged, false);
            if (!itemAct ||
                makeBatchKey(itemAct->mProgramObject, itemPulled, item.mMeshBinding, itemAux,
                             item.mStochasticRank, 1u, doubleSided ? 1u : 0u) != headKeyBase)
            {
                break;
            }
        }

        std::uint8_t texSlot = 0;
        if (!resolvePlainAlphaSlot(item, texSlot))
        {
            break;
        }
        acc.push(item.mMeshBinding, pulled, texSlot);
        ++consumed;
    }

    bool flushedOk = false;
    if (consumed > 0)
    {
        auto finalKey = headKeyBase;
        finalKey.usedSlotMask = usedSlotMask;
        flushedOk = acc.flush(*rt, finalKey, viewUbo, auxBuf, /*positionsOnly=*/false, rigged, [&]()
        {
            if (motionCollecting)
            {
                gPipeline.mAlphaSTMotion.submit(*activeShader, &*first, consumed, /*verified=*/true);
            }
        });
    }

    if (zeroMinAlpha)
    {
        activeShader->setMinimumAlpha(0.01f);
    }
    return flushedOk ? consumed : 0;
}

bool submitAlphaEmissiveOne(LLDrawInfo& draw,
                            LLGLSLShader& baseShader,
                            bool rigged,
                            bool isPbr)
{
    auto* rt = llgeometry::meshRuntime();
    if (!rt || !draw.mCount || !canDraw(draw, baseShader))
    {
        return false;
    }
    auto viewUbo = gCachedView.acquire(*rt, currentNearClip());
    if (!viewUbo)
    {
        return false;
    }

    LLGLSLShader* chosen = selectVariant(baseShader, draw.mMeshBinding);
    if (!chosen)
    {
        return false;
    }
    const bool pulled = (chosen == baseShader.mMeshPulledVariant);
    if (LLGLSLShader::sCurBoundShaderPtr != chosen)
    {
        chosen->bind();
    }
    if (!isPbr)
    {
        chosen->uniform1f(LLShaderMgr::EMISSIVE_BRIGHTNESS, 1.f);
    }

    llsurface::Bindings surfaces;
    if (rigged && !surfaces.skin(*chosen, draw.mAvatar, draw.mSkinInfo))
    {
        baseShader.bind();
        return false;
    }

    const bool doubleSided = isPbr && draw.mGLTFMaterial.notNull() && draw.mGLTFMaterial->mDoubleSided;
    LLGLDisable cullDisable(doubleSided ? GL_CULL_FACE : 0);
    if (isPbr && draw.mGLTFMaterial.notNull())
    {
        draw.mGLTFMaterial->bind(draw.mTexture);
    }
    else if (draw.mTexture.notNull())
    {
        gGL.getTexUnit(0)->bindFast(draw.mTexture);
    }
    else
    {
        gGL.getTexUnit(0)->unbindFast(LLTexUnit::TT_TEXTURE);
    }

    const GLuint auxBuf = resolveAuxBuffer(*rt, draw.mMeshBinding, /*positionsOnly=*/false, rigged, false);
    const auto key = makeBatchKey(chosen->mProgramObject, pulled, draw.mMeshBinding, auxBuf,
                                  draw.mStochasticRank, 1u, doubleSided ? 1u : 0u);
    auto& acc = scratchBatch();
    acc.clear();
    acc.push(draw.mMeshBinding, pulled, 0u);
    const bool ok = acc.flush(*rt, key, viewUbo, auxBuf, /*positionsOnly=*/false, rigged);
    baseShader.bind();
    return ok;
}

bool submitDebugAlphaHighlight(const LLDrawInfo& params, const LLColor4& color)
{
    auto* rt = llgeometry::meshRuntime();
    LLGLSLShader* curShader = LLGLSLShader::sCurBoundShaderPtr;
    if (!rt || !curShader || !params.mCount || !params.mMeshBinding.valid)
    {
        return false;
    }
    const bool rigged = params.mAvatar.notNull();
    if (rigged && (!params.mSkinInfo || !llmeshscene::actorReadyForMeshStore(params.mAvatar.get())))
    {
        return false;
    }
    LLGLSLShader* chosen = selectVariant(*curShader, params.mMeshBinding);
    if (!chosen)
    {
        return false;
    }
    auto viewUbo = gCachedView.acquire(*rt, currentNearClip());
    if (!viewUbo)
    {
        return false;
    }
    const bool pulled = (chosen == curShader->mMeshPulledVariant);
    const GLuint auxBuf = resolveAuxBuffer(*rt, params.mMeshBinding, /*positionsOnly=*/false, rigged, false);
    chosen->bind();
    const GLint chLoc = glGetUniformLocation(chosen->mProgramObject, "highlight_channel");
    if (chLoc >= 0)
    {
        glUniform1i(chLoc, 0);
    }
    llsurface::Bindings surfaces;
    if (rigged && !surfaces.skin(*chosen, params.mAvatar, params.mSkinInfo))
    {
        curShader->bind();
        return false;
    }
    const LLColor4U packedColor(color);
    const std::uint8_t overrideTint[4]{packedColor.mV[0], packedColor.mV[1], packedColor.mV[2], packedColor.mV[3]};
    auto& acc = scratchBatch();
    acc.clear();
    // The fallback VBO offset is group-relative. A mesh binding owns exactly
    // one face and uses the slice's own first index even in a mixed group.
    acc.push(params.mMeshBinding, pulled, 0u, 0u, 0u, overrideTint);
    const auto key = makeBatchKey(chosen->mProgramObject, pulled, params.mMeshBinding, auxBuf);
    const bool ok = acc.flush(*rt, key, viewUbo, auxBuf, /*positionsOnly=*/false, rigged);
    curShader->bind();
    return ok;
}

// ---------------------------------------------------------------------------
// 5C-1 / 5C-2 / 5D (H2): Build-Mode Face Selection Highlight without mVertexBufferGLTF Cloning
// ---------------------------------------------------------------------------
bool submitSelectedFace(LLFace& face, LLViewerTexture* image, const LLColor4& color)
{
    auto* rt = llgeometry::meshRuntime();
    LLGLSLShader* curShader = LLGLSLShader::sCurBoundShaderPtr;
    if (!rt || !curShader || !face.meshBinding().valid)
    {
        return false;
    }

    const bool rigged = face.isState(LLFace::RIGGED) && face.mAvatar != nullptr && face.mSkinInfo.notNull();
    if (rigged != face.meshBinding().slice.schema.weighted ||
        (face.getVertexBuffer() && !llmeshscene::volumeReadyForMeshStore(face.getDrawable()->getVOVolume())))
    {
        return false;
    }

    LLGLSLShader* baseForFace = curShader;
    if (rigged && curShader->mRiggedVariant && curShader->mRiggedVariant->isComplete())
    {
        baseForFace = curShader->mRiggedVariant;
    }

    LLGLSLShader* chosen = selectVariant(*baseForFace, face.meshBinding());
    if (!chosen)
    {
        return false;
    }

    auto viewUbo = gCachedView.acquire(*rt, currentNearClip());
    if (!viewUbo)
    {
        return false;
    }

    const bool pulled = (chosen == baseForFace->mMeshPulledVariant);
    const GLuint auxBuf = resolveAuxBuffer(*rt, face.meshBinding(), /*positionsOnly=*/false, rigged, false);

    gGL.getTexUnit(0)->bind(image);
    chosen->bind();
    gGL.diffuseColor4fv(color.mV);
    const GLint chLoc = glGetUniformLocation(chosen->mProgramObject, "highlight_channel");
    if (chLoc >= 0)
    {
        glUniform1i(chLoc, mapHighlightChannelToGltfSlot());
    }

    llsurface::Bindings surfaces;
    if (rigged && !surfaces.skin(*chosen, face.mAvatar, face.mSkinInfo))
    {
        curShader->bind();
        return false;
    }

    const LLColor4U packedColor(color);
    const std::uint8_t overrideTint[4]{packedColor.mV[0], packedColor.mV[1], packedColor.mV[2], packedColor.mV[3]};

    auto& acc = scratchBatch();
    acc.clear();
    acc.push(face.meshBinding(), pulled, 0u, 0u, 0u, overrideTint);
    const auto key = makeBatchKey(chosen->mProgramObject, pulled, face.meshBinding(), auxBuf);
    const bool ok = acc.flush(*rt, key, viewUbo, auxBuf, /*positionsOnly=*/false, rigged);

    curShader->bind();
    return ok;
}

SubmissionCounters counters() noexcept
{
    return gCounters;
}

void resetCounters() noexcept
{
    gCounters = {};
}

#endif // LL_HAS_GL46_DEVICE
} // namespace llmeshdraw
