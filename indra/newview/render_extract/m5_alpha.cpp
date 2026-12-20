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
#include "llshadermgr.h"
#include <cstdlib>
#include <cstring>

extern bool gSnapshot;
extern bool gCubeSnapshot;

namespace render_extract::m5_alpha
{
namespace
{
using namespace render::alpha_stream;
namespace diag = render::input_diagnostics;

struct TextureAudit
{
    Id ready{}, fallback{}, blocked{}, direct{}, grey{}, nullImage{}, flat{}, unused{}, unresolved{};
    Id checks[3]{}, defaults[3]{}, different{}, samplers{};
    std::array<Id,6> routes{};
    std::array<bool,3> checked{};
    bool configured{}, sample{};

    void start()
    {
        if (configured) return;
        configured=true;
#if LL_WINDOWS
        char flag[2]{};
        size_t size{};
        sample=!getenv_s(&size,flag,sizeof(flag),"VKSTORM_TEST_TEXTURES") && size==2 && flag[0]=='1';
#endif
    }

    // Sample at most one ordinary bind per pass on selected displays.
    // Capture transient defaults immediately. Counts cover attempts, so
    // a run with any rejected frames cannot qualify the handoff.
    void verify(const Binding& b,unsigned pass)
    {
        ++routes[unsigned(b.route)];
        if (!sample || !b.name || pass>=3) return;
        const bool loading=b.route==Route::grey || b.route==Route::nullImage;
        auto& count=loading ? defaults[pass] : checks[pass];
        if (count>=32) return;
        if (!loading)
        {
            if (checked[pass] || (count && m5::display()%47)) return;
            checked[pass]=true;
        }
        ++count;
        GLint actual=0,sampler=0;
        glGetIntegeri_v(GL_TEXTURE_BINDING_2D,b.unit,&actual);
        glGetIntegeri_v(GL_SAMPLER_BINDING,b.unit,&sampler);
        different+=U32(actual)!=b.name;
        samplers+=sampler!=0;
    }

    void publish(const Frame& frame)
    {
        ready+=frame.stats.ready;
        fallback+=frame.stats.fallback;
        blocked+=frame.stats.blocked;
        direct+=routes[unsigned(Route::direct)];
        grey+=routes[unsigned(Route::grey)];
        nullImage+=routes[unsigned(Route::nullImage)];
        flat+=routes[unsigned(Route::flat)];
        unused+=routes[unsigned(Route::unused)];
        unresolved+=routes[unsigned(Route::unresolved)];
    }
};

struct Session
{
    Recorder recorder;
    std::vector<Texture> maps;
    Id accepted{}, rejected{};
    Stats last;
    diag::Textures frameMaps, totals;
    TextureAudit audit;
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
    const auto& a=session.audit;
    LL_INFOS("Pipeline") << "M5 texture handoff " << phase << " frames=" << t.frames
        << " commands=" << t.commands << " ready=" << a.ready << " fallback=" << a.fallback
        << " blocked=" << a.blocked << " direct=" << a.direct << " grey=" << a.grey
        << " null_image=" << a.nullImage << " flat=" << a.flat << " unused=" << a.unused
        << " unresolved=" << a.unresolved
        << " total_checks=" << a.checks[0] << " depth_checks=" << a.checks[1] << " accum_checks=" << a.checks[2]
        << " total_defaults=" << a.defaults[0] << " depth_defaults=" << a.defaults[1] << " accum_defaults=" << a.defaults[2]
        << " different=" << a.different << " samplers=" << a.samplers << LL_ENDL;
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
// doesn't sample. Keep the requested asset separate from the current route.
diag::Missing material(State& s, const LLDrawInfo& d,Stage stage,const Bindings* bindings)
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
    const auto append=[&](Map role,const LLViewerTexture* texture,unsigned index=0)
    {
        readSlot(role,texture);
        auto& slot=session.maps.back();
        if (bindings && stage!=Stage::residual)
        {
            auto& b=slot.bindings[Word(stage)];
            const bool disabled=s.family==Family::material && s.shaderMask<16 &&
                ((role==Map::normal && !(s.shaderMask&8u)) || (role==Map::packed && !(s.shaderMask&4u)));
            const bool alphaOnly=s.family==Family::material && role!=Map::base && stage!=Stage::accumulation &&
                (s.fullbright || !(s.gloss>0.f || s.environment>0.f));
            const auto shader=LLGLSLShader::sCurBoundShaderPtr;
            const bool indexed=role==Map::base && s.family!=Family::pbr && d.mTextureList.size()>1;
            const bool inRange=!indexed || (shader && shader->mFeatures.mIndexedTextureChannels>0 &&
                index<unsigned(shader->mFeatures.mIndexedTextureChannels));
            if (disabled || alphaOnly) b.route=Route::unused;
            else if (inRange)
            {
                b=bindings->result(role,index);
                if (b.route==Route::direct && b.name!=slot.name) b={};
            }
            session.audit.verify(b,Word(stage));
        }
        if (stage!=Stage::total || slot.name) return;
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
        unsigned unit=0;
        for (const auto& texture : d.mTextureList) append(Map::base, texture.get(),unit++);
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

bool collecting() noexcept
{
    return session.recorder.active() && mainView();
}

unsigned Bindings::key(Map role,unsigned index)
{
    static_assert(LL_NUM_TEXTURE_LAYERS==32);
    return role==Map::base ? (index<32 ? index : 35) : 31+unsigned(role);
}

void Bindings::submit(Map role,unsigned index,int unit,LLViewerTexture* texture,bool flat)
{
    const unsigned id=key(role,index);
    if (id>=std::size(slots) || unit>=int(LL_NUM_TEXTURE_LAYERS))
    {
        if (unit>=0) gGL.getTexUnit(unit)->bindFast(texture);
        return;
    }
    present|=std::uint64_t(1)<<id;
    auto& slot=slots[id];
    if (unit<0)
    {
        slot={LL_NUM_TEXTURE_LAYERS,0,false};
        return;
    }
    const unsigned bit=1u<<unit;
    aliases|=used&bit;
    used|=bit;
    slot={unsigned(unit),texture->hasGLTexture() ? texture->getTexName() : 0u,flat};
    // Single execution through the viewer's cached GL 4.6 texture unit.
    // This also requests deleted images, binds the actual grey fallback
    // and applies dirty options. Never bind a guessed fallback ourselves.
    gGL.getTexUnit(unit)->bindFast(texture);
}

void Bindings::sampler(LLGLSLShader* shader,int uniform,LLViewerTexture* texture,bool flat)
{
    Map role;
    switch (uniform)
    {
    case LLShaderMgr::DIFFUSE_MAP: role=Map::base; break;
    case LLShaderMgr::BUMP_MAP: role=Map::normal; break;
    case LLShaderMgr::SPECULAR_MAP: role=Map::packed; break;
    case LLShaderMgr::EMISSIVE_MAP: role=Map::emissive; break;
    default: shader->bindTexture(uniform,texture); return;
    }
    if (uniform<0 || size_t(uniform)>=shader->mTexture.size())
    {
        shader->bindTexture(uniform,texture);
        return;
    }
    submit(role,0,shader->getTextureChannel(uniform),texture,flat);
}

void Bindings::base(unsigned unit,LLViewerTexture* texture)
{
    submit(Map::base,unit,int(unit),texture,false);
}

Binding Bindings::result(Map role,unsigned index) const
{
    const unsigned id=key(role,index);
    if (id>=std::size(slots) || !(present&(std::uint64_t(1)<<id))) return {};
    const auto& slot=slots[id];
    if (slot.unit==LL_NUM_TEXTURE_LAYERS) return {0,0,Route::unused};
    if (aliases&(1u<<slot.unit)) return {};
    const auto unit=gGL.getTexUnit(slot.unit);
    if (unit->getCurrType()!=LLTexUnit::TT_TEXTURE) return {};
    const auto published=[](const LLViewerTexture* image)
    {
        return image && image->hasGLTexture() ? image->getTexName() : 0u;
    };
    return Binding::observed(slot.unit,slot.selected,unit->getCurrTexture(),
        slot.selected ? 0u : published(LLViewerFetchedTexture::sDefaultImagep.get()),
        slot.selected ? 0u : published(LLViewerTexture::sNullImagep.get()),slot.flat);
}

void begin() noexcept
{
    auto& s = session;
    s.recorder.cancel();
    s.started = mainView();
    if (!s.started) return;
    s.audit.start();
    s.audit.routes={};
    s.audit.checked={};
    s.frameMaps={};
    s.view = {m5::display(), gPipeline.mAlphaSTWidth, gPipeline.mAlphaSTHeight,
              gPipeline.getAlphaStochasticPassSamples(), gPipeline.getAlphaStochasticFrame(),
              gPipeline.mAlphaSTFBO, bool(LLPipeline::sUnderWaterRender)};
    s.recorder.begin(s.view);
}

void draw(unsigned phase, bool rigged, bool particle, const LLDrawInfo& info,const Bindings* bindings) noexcept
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
        const auto worst=material(state,info,stage,bindings);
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
        s.audit.publish(*s.recorder.latest(s.view.display));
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
