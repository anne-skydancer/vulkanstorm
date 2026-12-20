// SPDX-License-Identifier: GPL-3.0-or-later
#include "../llviewerprecompiledheaders.h"
#include "m5_alpha.h"
#include "m5_display.h"
#include "../../../experiments/llrender/adapters/input_diagnostics.h"
#include "../lldrawpoolalpha.h"
#include "../llspatialpartition.h"
#include "../pipeline.h"
#include "llglslshader.h"
#include "llimagegl.h"
#include "llmaterial.h"
#include <cstring>

extern bool gSnapshot;
extern bool gCubeSnapshot;

namespace render_extract::m5_alpha
{
namespace
{
using namespace render::alpha_stream;
namespace diag = render::input_diagnostics;

struct Session
{
    Recorder recorder;
    std::vector<Texture> maps;
    Id accepted{}, rejected{};
    Stats last;
    diag::Textures frameMaps, totals;
    View view;
    bool started{};
};
thread_local Session session;

bool mainView() noexcept
{
    return m5::active() && !gSnapshot && !gCubeSnapshot && gPipeline.mRT == &gPipeline.mMainRT;
}

void report(const Session& s)
{
    const auto& a = s.last;
    LL_INFOS("Pipeline") << "M5 ordered alpha display=" << s.view.display
        << " target=" << s.view.width << 'x' << s.view.height << " samples=" << s.view.samples
        << " total/depth/accum/residual=" << a.submitted[0] << '/' << a.submitted[1]
        << '/' << a.submitted[2] << '/' << a.submitted[3]
        << " triangles=" << a.triangles << " residual_triangles=" << a.residualTriangles
        << " rigged=" << a.rigged << " particles=" << a.particles << " custom=" << a.customBlend
        << " glare=" << a.glare << " glow=" << a.glow << " animated=" << a.animated
        << " missing=" << a.missing << " unverified=" << a.unverified
        << " commands=" << a.commands << " runs=" << a.runs
        << " consistent=" << a.consistent << " accepted=" << s.accepted
        << " rejected=" << s.rejected << LL_ENDL;
}

bool threadedUploads()
{
    return LLImageGLThread::sEnabledTextures || LLImageGLThread::sEnabledMedia;
}

void reportTextures(const char* phase)
{
    const auto& t=session.totals;
    LL_INFOS("Pipeline") << "M5 texture inputs " << phase << " frames=" << t.frames
        << " commands=" << t.commands << " missing=" << t.missing
        << " required=" << t.required << " uncertain=" << t.uncertain << " unused=" << t.unused
        << " absent_slots=" << t.absent << " unnamed_slots=" << t.unnamed
        << " disabled_slots=" << t.disabled << " indexed_slots=" << t.indexed
        << " normal_choice_slots=" << t.normalChoice << " unknown_slots=" << t.unknown
        << " required_base=" << t.base << " required_normal=" << t.normal
        << " required_packed=" << t.packed << " required_emissive=" << t.emissive << LL_ENDL;
}

void readSlot(Map role, const LLViewerTexture* texture)
{
    auto& t = session.maps.emplace_back();
    t.role = role;
    if (!texture) return;
    t.asset = texture->getID().getDigest64();
    if (!texture->hasGLTexture()) return;
    const auto* gl = texture->getGLTexture();
    t.name = gl->getTexName();
    // LLImageGL::syncToMainThread publishes names on this thread. Discard
    // and dimensions, however, may already describe a worker's next upload.
    if (threadedUploads()) return;
    t.metadata = true;
    t.discard = gl->getDiscardLevel();
    t.width = Word(gl->getCurrentWidth());
    t.height = Word(gl->getCurrentHeight());
    t.format = gl->getPrimaryFormat();
    t.address = Word(gl->getAddressMode());
    t.filter = Word(gl->getFilteringOption());
    t.mipmaps = gl->getUseMipMaps();
}

// Logical inputs, including maps which the non-glare alpha-only variant
// doesn't sample. No bind, fetch, generation, readback or GL state query.
diag::Missing material(State& s, const LLDrawInfo& d,bool collect)
{
    s.material = d.mMaterialID.getDigest64();
    s.twoSided = d.mGLTFMaterial && d.mGLTFMaterial->mDoubleSided;
    s.fullbright = d.mFullbright;
    s.glow = d.mHasGlow || d.mVertexBuffer->hasDataType(LLVertexBuffer::TYPE_EMISSIVE);
    s.shaderMask = d.mShaderMask;
    s.blendSource = d.mBlendFuncSrc;
    s.blendDestination = d.mBlendFuncDst;
    s.customBlend = d.mBlendFuncSrc != LLRender::BF_SOURCE_ALPHA ||
                    d.mBlendFuncDst != LLRender::BF_ONE_MINUS_SOURCE_ALPHA;
    const auto* pbr = d.mGLTFMaterial.get();
    diag::Missing worst=diag::Missing::none;
    const auto append=[&](Map role,const LLViewerTexture* texture)
    {
        readSlot(role,texture);
        if (!collect || session.maps.back().name) return;
        const bool blended=s.family==Family::pbr;
        const bool unknownProgram=(pbr && !blended) || LLPipeline::sRenderingHUDs || LLPipeline::sShadowRender;
        const bool unknownNormal=blended && role==Map::normal && pbr->mNormalTexture &&
            (threadedUploads() || !pbr->mNormalTexture->hasGLTexture());
        worst=std::max(worst,session.frameMaps.classify(s,role,!blended && d.mTextureList.size()>1,
                                                       unknownProgram,unknownNormal,texture!=nullptr));
    };
    if (pbr && pbr->mAlphaMode == LLGLTFMaterial::ALPHA_MODE_BLEND)
    {
        s.family = Family::pbr;
        s.revision = pbr->getHash().getDigest64();
        s.alphaMode = Word(pbr->mAlphaMode);
        s.cutoff = pbr->mAlphaCutoff;
        // LLFetchedGLTFMaterial::bind overrides base AND emission for media.
        const auto* white = LLViewerFetchedTexture::sWhiteImagep.get();
        const auto* base = d.mTexture ? d.mTexture.get() : pbr->mBaseColorTexture.get();
        const auto* emissive = d.mTexture ? d.mTexture.get() : pbr->mEmissiveTexture.get();
        const auto* normal = pbr->mNormalTexture.get();
        append(Map::base, base ? base : white);
        // Keep the logical normal binding if the worker can change its
        // discard. An unverified entry cannot certify use of the fallback.
        append(Map::normal, normal && (threadedUploads() || !normal->hasGLTexture() ||
               normal->getDiscardLevel() <= 4) ?
               normal : LLViewerFetchedTexture::sFlatNormalImagep.get());
        append(Map::packed, pbr->mMetallicRoughnessTexture ?
               pbr->mMetallicRoughnessTexture.get() : white);
        append(Map::emissive, emissive ? emissive : white);
        return worst;
    }

    s.alphaMode = d.mDiffuseAlphaMode;
    s.cutoff = d.mAlphaMaskCutoff;
    if (d.mTextureList.size() > 1)
    {
        // Preserve holes and unit order in a multi-texture batch.
        for (const auto& texture : d.mTextureList) append(Map::base, texture.get());
    }
    else append(Map::base, d.mTexture.get());
    if (d.mMaterial)
    {
        s.family = Family::material;
        s.revision = d.mMaterial->getHash().getDigest64();
        s.gloss = d.mSpecColor.mV[VALPHA];
        s.specular = {d.mSpecColor.mV[VRED], d.mSpecColor.mV[VGREEN], d.mSpecColor.mV[VBLUE]};
        s.environment = d.mEnvIntensity;
        append(Map::normal, d.mNormalMap.get());
        append(Map::packed, d.mSpecularMap.get());
    }
    return worst;
}

Stage stageFor(unsigned phase)
{
    switch (phase)
    {
    case LLDrawPoolAlpha::ALPHA_ST_ALPHA:     return Stage::total;
    case LLDrawPoolAlpha::ALPHA_ST_DEPTH:     return Stage::depth;
    case LLDrawPoolAlpha::ALPHA_ST_ACCUM:     return Stage::accumulation;
    case LLDrawPoolAlpha::ALPHA_OIT_RESIDUAL: return Stage::residual;
    default: throw std::invalid_argument("untracked alpha pass");
    }
}
}

void begin() noexcept
{
    auto& s = session;
    s.recorder.cancel();
    s.started = mainView();
    if (!s.started) return;
    s.frameMaps={};
    s.view = {m5::display(), gPipeline.mAlphaSTWidth, gPipeline.mAlphaSTHeight,
              gPipeline.getAlphaStochasticPassSamples(), gPipeline.getAlphaStochasticFrame(),
              gPipeline.mAlphaSTFBO, bool(LLPipeline::sUnderWaterRender)};
    s.recorder.begin(s.view);
}

void draw(unsigned phase, bool rigged, bool particle, const LLDrawInfo& info) noexcept
{
    auto& s = session;
    if (!s.recorder.active()) return;
    try
    {
        const auto* vb = info.mVertexBuffer.get();
        if (!vb || !vb->getNumIndices() || vb->getIndicesSize() % vb->getNumIndices() ||
            info.mOffset > vb->getNumIndices() || info.mCount > vb->getNumIndices() - info.mOffset ||
            info.mEnd >= vb->getNumVerts() || rigged != info.mAvatar.notNull())
        {
            s.recorder.cancel();
            return;
        }
        Draw d;
        auto& state = d.state;
        // drawRange interprets mOffset as an index, not a byte offset.
        // These are the viewer's cached names after setBuffer().
        state.vertices = LLVertexBuffer::sGLRenderBuffer;
        state.indices = LLVertexBuffer::sGLRenderIndices;
        state.attributes = vb->getTypeMask();
        state.indexBytes = vb->getIndicesSize() / vb->getNumIndices();
        state.rigged = rigged;
        state.particle = particle;
        if (rigged)
        {
            state.avatar = info.mAvatar->getID().getDigest64();
            state.skin = info.mSkinInfo ? info.mSkinInfo->mHash : 0;
            const auto& palettes = info.mAvatar->mMatrixPaletteCache;
            const auto pose = palettes.find(state.skin);
            if (info.mSkinInfo && pose != palettes.end())
            {
                const auto& entry = pose->second;
                state.poseFrame = entry.mFrame;
                state.poseKnown = entry.mFrame == gFrameCount && !entry.mGLMp.empty() &&
                                  entry.mGLMp.size() == 12 * entry.mMatrixPalette.size();
            }
        }
        state.transformed = info.mModelMatrix != nullptr;
        if (state.transformed)
            std::memcpy(state.model.data(), info.mModelMatrix->mMatrix, sizeof(state.model));
        state.animated = info.mTextureMatrix != nullptr;
        if (state.animated)
            std::memcpy(state.uv.data(), info.mTextureMatrix->mMatrix, sizeof(state.uv));
        d.firstIndex = info.mOffset;
        d.count = info.mCount;
        d.start = info.mStart;
        d.end = info.mEnd;
        d.seed = info.mStochasticSeed;
        d.rank = info.mStochasticRank;
        s.maps.clear();
        // Count each ordinary command once. The recorder still validates
        // its maps against both later phases before publishing any totals.
        const auto stage=stageFor(phase);
        const auto worst=material(state,info,stage==Stage::total);
        if (stage==Stage::total) s.frameMaps.command(worst);
        s.recorder.record(stage,d,LLGLSLShader::sCurBoundShader,s.maps);
    }
    catch (...) { s.recorder.cancel(); }
}

render::alpha_stream::Stats finish(bool completed) noexcept
{
    auto& s = session;
    if (!s.started) return {};
    s.started = false;
    try
    {
        s.last = s.recorder.finish(completed && mainView() && m5::display() == s.view.display);
    }
    catch (...) { s.recorder.cancel(); s.last = {}; }
    if (s.last.consistent)
    {
        ++s.accepted;
        s.totals.publish(s.frameMaps);
    }
    else ++s.rejected;
    const auto count = s.accepted + s.rejected;
    if (count == 1 || count % 300 == 0 || (!s.last.consistent && s.rejected == 1))
    {
        try { report(s); reportTextures("progress"); } catch (...) {}
    }
    return s.last;
}

const render::alpha_stream::Frame* latest() noexcept
{
    return mainView() ? session.recorder.latest(m5::display()) : nullptr;
}

void stop() noexcept
{
    if (session.accepted || session.rejected)
    {
        try { report(session); reportTextures("closed"); } catch (...) {}
    }
    session = {};
}
} // namespace render_extract::m5_alpha
