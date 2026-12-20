// SPDX-License-Identifier: GPL-3.0-or-later
#include "../llviewerprecompiledheaders.h"
#include "m5_alpha.h"
#include "m5_display.h"
#include "../../../experiments/llrender/core/alpha_submission.h"
#include "../../../experiments/llrender/adapters/input_diagnostics.h"
#include "../lldrawpoolalpha.h"
#include "../llspatialpartition.h"
#include "../pipeline.h"
#include "llglslshader.h"
#include "llvertexbuffer.h"
#include "llmeshsupply.h"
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

namespace submission = render::alpha_submission;

struct GeometryAudit
{
    Id basic{}, legacy{}, pbr{}, animated{}, storage{}, uniform{}, paletteChecks{}, materialChecks{};
    Id attempts[3]{}, issued[3]{}, checks[3][2]{}, sampled[3][2]{};
    Id different{}, replay{}, device{}, rigid{}, rigged{}, indices{}, wide{}, offset{}, residual{}, gaps{};
    Id declined[5]{};

    // Test sessions only. Check both kinds of mesh on up to 16 displays
    // per phase. The stochastic framebuffer is bound outside LLRenderTarget.
    bool verify(const View& view,unsigned pass,const State& state,Word program,const Bindings& inputs,Word seed)
    {
        auto& last=sampled[pass][state.rigged];
        auto& count=checks[pass][state.rigged];
        if (count>=16 || last==view.display || (last && view.display%47)) return !different;
        last=view.display;
        ++count;
        // The GL device verifies the actual buffers after binding its VAO.
        GLint shader{},target{},output{};
        glGetIntegerv(GL_CURRENT_PROGRAM,&shader);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&target);
        glGetIntegerv(GL_DRAW_BUFFER0,&output);
        const GLint expected[]={GL_COLOR_ATTACHMENT1,GL_NONE,GL_COLOR_ATTACHMENT0};
        different+=Word(shader)!=program || Word(target)!=view.target || output!=expected[pass];
        auto* current=LLGLSLShader::sCurBoundShaderPtr;
        if (state.rigged)
        {
            const auto& pose=inputs.pose;
            GLint bound{},value=-2;
            glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,LLGLSLShader::SSBO_SKIN_PALETTE,&bound);
            const auto location=current->getUniformLocation(LLShaderMgr::SKIN_PALETTE_OFFSET);
            if (location>=0) glGetUniformiv(program,location,&value);
            different+=pose.buffer ? Word(bound)!=pose.buffer || value!=GLint(pose.offset) :
                       (location>=0 && value!=-1);
            ++paletteChecks;
        }
        if (pass==Word(Stage::depth))
        {
            const auto location=current->getUniformLocation(LLShaderMgr::ALPHA_ST_SEED);
            GLint value{};
            if (location>=0) { glGetUniformiv(program,location,&value); different+=Word(value)!=seed; }
        }
        const auto scalar=[&](U32 slot,float value)
        {
            const auto location=current->getUniformLocation(slot);
            if (location<0) return;
            GLfloat actual{};
            glGetUniformfv(program,location,&actual);
            different+=actual!=value;
            ++materialChecks;
        };
        if (state.values.family==render::alpha_material::Family::pbr)
        {
            scalar(LLShaderMgr::ROUGHNESS_FACTOR,state.values.roughness);
            scalar(LLShaderMgr::METALLIC_FACTOR,state.values.metallic);
        }
        else
        {
            scalar(LLShaderMgr::ENVIRONMENT_INTENSITY,state.values.environment);
            scalar(LLShaderMgr::EMISSIVE_BRIGHTNESS,state.values.brightness);
        }
        return !different;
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
    GeometryAudit geometry;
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
    const auto& g=session.geometry;
    // Include actual submissions even if a subsequent pass invalidated
    // publication. Such a session must not qualify as a complete handoff.
    LL_INFOS("Pipeline") << "M5 alpha geometry " << phase << " frames=" << (session.accepted+session.rejected)
        << " rejected=" << session.rejected
        << " total=" << g.attempts[0] << " depth=" << g.attempts[1] << " accum=" << g.attempts[2]
        << " issued_total=" << g.issued[0] << " issued_depth=" << g.issued[1] << " issued_accum=" << g.issued[2]
        << " rigid=" << g.rigid << " rigged=" << g.rigged << " indices=" << g.indices
        << " wide=" << g.wide << " offset=" << g.offset << " residual=" << g.residual
        << " gaps=" << g.gaps << " replay=" << g.replay << " device=" << g.device
        << " state=" << g.declined[1] << " range=" << g.declined[2]
        << " pose=" << g.declined[3] << " binding=" << g.declined[4]
        << " total_rigid=" << g.checks[0][0] << " depth_rigid=" << g.checks[1][0]
        << " accum_rigid=" << g.checks[2][0] << " total_rigged=" << g.checks[0][1]
        << " depth_rigged=" << g.checks[1][1] << " accum_rigged=" << g.checks[2][1]
        << " different=" << g.different << LL_ENDL;
    LL_INFOS("Pipeline") << "M5 alpha state " << phase << " basic=" << g.basic
        << " legacy=" << g.legacy << " pbr=" << g.pbr << " animated=" << g.animated
        << " storage=" << g.storage << " uniform=" << g.uniform
        << " palette_checks=" << g.paletteChecks << " material_checks=" << g.materialChecks << LL_ENDL;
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
            if (indexed && !texture && Texture::gap(d.mFaceTextureUnits,index,d.mTextureList.size()))
            {
                // A proven gap is never sampled. Preserve the sparse unit
                // number without borrowing a previous draw's texture.
                slot.indexedGap=true;
                b={index,0,Route::unused};
                if (stage==Stage::total) ++session.geometry.gaps;
            }
            else if (disabled || alphaOnly) b.route=Route::unused;
            else if (inRange)
            {
                b=bindings->result(role,index);
                if (b.route==Route::direct && b.name!=slot.name) b={};
            }
            session.audit.verify(b,Word(stage));
        }
        if (stage!=Stage::total || slot.name || slot.indexedGap) return;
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

void Bindings::animate(const float* matrix)
{
    animated=true;
    std::memcpy(uv.data(),matrix,sizeof(uv));
    gGL.loadMatrix(uv.data());
}

void Bindings::seed(LLGLSLShader& shader,unsigned value)
{
    // The viewer's uniform1i cache converts to float. Adjacent 32-bit
    // coverage seeds above 2^24 can compare equal. Preserve the exact bits.
    const GLint location=shader.getUniformLocation(LLShaderMgr::ALPHA_ST_SEED);
    if (location<0) return;
    shader.mValue.invalidate(location);
    glUniform1i(location,GLint(value));
}

void Palettes::restore() noexcept
{
#if LL_WINDOWS
    if (!active) return;
    constexpr auto slot=LLGLSLShader::SSBO_SKIN_PALETTE;
    if (borrowed && size>0)
    {
        const GLintptr beginOffset=GLintptr(start);
        const GLsizeiptr length=GLsizeiptr(size);
        glBindBuffersRange(GL_SHADER_STORAGE_BUFFER,slot,1,&borrowed,&beginOffset,&length);
    }
    else glBindBuffersBase(GL_SHADER_STORAGE_BUFFER,slot,1,&borrowed);
    active=0;
#endif
}

bool Palettes::bind(LLDrawInfo& draw,Bindings& batch)
{
    auto* shader=LLGLSLShader::sCurBoundShaderPtr;
    if (!shader || !draw.mSkinInfo || !draw.mAvatar) return false;
    const auto& entry=draw.mAvatar->updateSkinInfoMatrixPalette(draw.mSkinInfo);
    const auto joints=U32(entry.mMatrixPalette.size());
    if (!joints || entry.mGLMp.size()!=12ull*joints || entry.mFrame!=gFrameCount) return false;
    const auto id=m5::display();
#if LL_WINDOWS
    if (shader->getUniformLocation(LLShaderMgr::SKIN_PALETTE_OFFSET)>=0)
        batch.pose=m5::alphaPalette(id,&entry,entry.mGLMp.data(),joints);
    if (batch.pose.buffer)
    {
        if (!active)
        {
            constexpr auto slot=LLGLSLShader::SSBO_SKIN_PALETTE;
            GLint previous{};
            glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,slot,&previous);
            borrowed=GLuint(previous);
            if (borrowed)
            {
                GLint64 offset{},length{};
                glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,slot,&offset);
                glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,slot,&length);
                start=offset;
                size=length;
            }
            // Multi-bind leaves the generic storage binding unchanged.
            active=batch.pose.buffer;
            glBindBuffersBase(GL_SHADER_STORAGE_BUFFER,slot,1,&active);
        }
        shader->uniform1i(LLShaderMgr::SKIN_PALETTE_OFFSET,S32(batch.pose.offset));
        return true;
    }
#endif
    // A busy slice never waits or reuses a previous display's transforms.
    restore();
    batch.pose={0,0,joints,id};
    shader->uniform1i(LLShaderMgr::SKIN_PALETTE_OFFSET,-1);
    shader->uniformMatrix3x4fv(LLShaderMgr::AVATAR_MATRIX,joints,false,
                               const_cast<GLfloat*>(entry.mGLMp.data()));
    return true;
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

bool compatible(const LLDrawInfo& a,const LLDrawInfo& b,bool depth) noexcept
{
    // Both draws execute under the first draw's bindings. No sorting,
    // texture aliasing, palette switch, independent emission or animation.
    const auto* av=a.mVertexBuffer.get();
    const auto* bv=b.mVertexBuffer.get();
    if (!av || !bv || !av->volume() || !bv->volume() ||
        av->volume()->vertices!=bv->volume()->vertices || av->volume()->indices!=bv->volume()->indices ||
        av->elementSource().stride!=bv->elementSource().stride || av->hasDataType(LLVertexBuffer::TYPE_EMISSIVE) ||
        a.mModelMatrix!=b.mModelMatrix || a.mAvatar.get()!=b.mAvatar.get() ||
        a.mSkinInfo.get()!=b.mSkinInfo.get() || a.mFullbright!=b.mFullbright ||
        a.mTextureMatrix || b.mTextureMatrix || a.mStochasticRank!=b.mStochasticRank ||
        (depth && a.mStochasticSeed!=b.mStochasticSeed) ||
        a.mBlendFuncSrc!=b.mBlendFuncSrc || a.mBlendFuncDst!=b.mBlendFuncDst ||
        a.mGLTFMaterial.get()!=b.mGLTFMaterial.get() || a.mShaderMask!=b.mShaderMask ||
        a.mTexture.get()!=b.mTexture.get() || a.mTextureList!=b.mTextureList ||
        a.mFaceTextureUnits!=b.mFaceTextureUnits || a.mNormalMap.get()!=b.mNormalMap.get() ||
        a.mSpecularMap.get()!=b.mSpecularMap.get() || bool(a.mMaterial)!=bool(b.mMaterial)) return false;
    return !a.mMaterial || (a.mEnvIntensity==b.mEnvIntensity &&
        std::memcmp(a.mSpecColor.mV,b.mSpecColor.mV,sizeof(a.mSpecColor.mV))==0);
}

void flush(Run& run) noexcept
{
    if (!run.size) return;
    const auto& first=run.draws[0];
    if (!m5::submitAlpha(session.view.display,first.mesh,first.command,first.sample,run.draws,run.size))
    {
        // A pre-issue device failure returns the entire run to the host.
        // No callback or host state mutation occurs between enqueue and here.
        session.geometry.device+=run.size;
        for (unsigned i=0;i<run.size;++i)
        {
            auto& d=*run.sources[i];
            d.mVertexBuffer->setBuffer();
            d.mVertexBuffer->drawRange(LLRender::TRIANGLES,d.mStart,d.mEnd,d.mCount,d.mOffset);
        }
    }
    run.size=0;
}

bool submit(unsigned phase, bool rigged, bool particle, LLDrawInfo& info,
            const Bindings* bindings, bool privateReplay,Run* run) noexcept
{
    auto& s = session;
    if (!s.recorder.active()) return false;
    auto& g=s.geometry;
    submission::Command command;
    render::alpha_owned::Mesh mesh;
    bool sample=false;
    unsigned pass{};
    try
    {
        const auto* vb = info.mVertexBuffer.get();
        if (!vb || !vb->getNumIndices() ||
            info.mOffset > vb->getNumIndices() || info.mCount > vb->getNumIndices() - info.mOffset ||
            info.mEnd >= vb->getNumVerts() || rigged != info.mAvatar.notNull())
        {
            s.recorder.cancel();
            return false;
        }
        const auto src=vb->elementSource();
        Draw d;
        auto& state = d.state;
        // Snapshot the publisher directly. The previous draw can have a
        // completely different VAO. A mapped source takes the host path.
        state.geometryRevision = vb->publishedRevision();
        state.vertices = src.vertices;
        state.indices = src.indices;
        state.attributes = vb->getTypeMask();
        state.indexBytes = src.stride;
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
        state.animated = bindings ? bindings->animated : info.mTextureMatrix != nullptr;
        if (bindings)
        {
            state.values=bindings->material.packet;
            if (state.animated) state.uv=bindings->uv;
        }
        else if (state.animated)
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
        const auto program=LLGLSLShader::sCurBoundShader;
        s.recorder.record(stage,d,program,s.maps);
        if (stage==Stage::residual) { ++g.residual; return false; }
        pass=Word(stage);
        ++g.attempts[pass];
        if (privateReplay) { ++g.replay; return false; }
        const auto* shader=LLGLSLShader::sCurBoundShaderPtr;
        if (!s.recorder.active() || !bindings || !state.values.complete() ||
            (rigged && (bindings->pose.display!=s.view.display || !bindings->pose.joints)) ||
            !shader || !mainView() || LLPipeline::sShadowRender ||
            LLPipeline::sRenderingHUDs || LLPipeline::sImpostorRender ||
            s.view.seedFrame!=gPipeline.getAlphaStochasticFrame() || s.view.target!=gPipeline.mAlphaSTFBO)
        {
            ++g.declined[unsigned(submission::Decline::state)];
            return false;
        }
        const submission::Source source{src.vertices,src.indices,vb->getNumVerts(),vb->getNumIndices(),
            vb->getIndicesSize(),src.type==GL_UNSIGNED_SHORT ? 2u : src.type==GL_UNSIGNED_INT ? 4u : 0u,
            shader->mProgramObject,shader->mAttributeMask,gFrameCount};
        const auto reason=submission::prepare(command,stage,d,source,program,s.maps);
        if (reason!=submission::Decline::none)
        {
            ++g.declined[unsigned(reason)];
            return false;
        }
        // Match LLVertexBuffer::drawRange's matrix and debugging contract.
        llassert(vb->validateRange(info.mStart,info.mEnd,info.mCount,info.mOffset));
        gGL.syncMatrices();
        STOP_GLERROR;
        using VB=LLVertexBuffer;
        using F=render::alpha_owned::Format;
        static_assert(VB::TYPE_MAX==14);
        constexpr F formats[]={F::float3,F::float3,F::float2,F::float2,F::float2,F::float2,
                               F::color,F::color,F::float4,F::float1,F::float4,F::float4,F::joints,F::index};
        mesh.revision=state.geometryRevision;
        if (!mesh.revision || mesh.revision!=vb->publishedRevision())
        {
            ++g.declined[unsigned(submission::Decline::state)];
            return false;
        }
        mesh.vertices=src.vertices;
        mesh.indices=src.indices;
        mesh.vertexBytes=vb->getSize();
        mesh.indexBytes=vb->getIndicesSize();
        mesh.restoreArray=VB::boundVertexArray();
        mesh.mask=shader->mAttributeMask;
        const auto* volume=vb->volume();
        if (volume)
        {
            if (!llmesh::active || !volume->covers(*vb,llmesh::active->epoch))
            {
                ++g.declined[unsigned(submission::Decline::range)];
                return false;
            }
            mesh.token=volume->token;
            mesh.indexOffset=volume->indexOffset;
            mesh.baseVertex=volume->baseVertex;
            mesh.pageBytes=volume->vertexCapacity*VB::calcVertexSize(volume->layout);
            mesh.pageIndexBytes=volume->indexCapacity;
        }
        for (U32 i=0;i<VB::TYPE_MAX;++i)
        {
            const bool alias=i==VB::TYPE_COLOR && (mesh.mask&VB::MAP_EMISSIVE);
            if (!alias && !(mesh.mask&(1u<<i))) continue;
            const auto field=alias ? VB::TYPE_EMISSIVE : i==VB::TYPE_TEXTURE_INDEX ?
                VB::TYPE_VERTEX : VB::AttributeType(i);
            mesh.attributes[i]={(volume ? volume->planes[field] : vb->getOffset(field))+(i==VB::TYPE_TEXTURE_INDEX ? 12u : 0u),
                                VB::sTypeSize[field],formats[i]};
        }
        const auto checks=g.checks[pass][rigged];
        if (s.audit.sample && (s.audit.different || s.audit.samplers ||
            !g.verify(s.view,pass,state,program,*bindings,d.seed)))
        {
            ++g.declined[unsigned(submission::Decline::state)];
            return false;
        }
        sample=checks!=g.checks[pass][rigged];
    }
    catch (...) { s.recorder.cancel(); return false; }
    // No cancellation, exception fallback or duplicate draw after issue.
    if (run)
    {
        if (!mesh.token || run->size>=Run::limit) return false;
        run->sources[run->size]=&info;
        run->draws[run->size++]={mesh,command,sample,rigged && bindings->pose.buffer!=0};
    }
    else if (!m5::submitAlpha(s.view.display,mesh,command,sample)) { ++g.device; return false; }
    const auto family=bindings->material.packet.family;
    g.basic+=family==render::alpha_material::Family::basic;
    g.legacy+=family==render::alpha_material::Family::material;
    g.pbr+=family==render::alpha_material::Family::pbr;
    g.animated+=bindings->animated;
    if (rigged) ++(bindings->pose.buffer ? g.storage : g.uniform);
    ++g.issued[pass];
    ++(rigged ? g.rigged : g.rigid);
    g.indices+=command.count;
    g.wide+=command.indexBytes==4;
    g.offset+=command.firstIndex!=0;
    STOP_GLERROR;
    return true;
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
