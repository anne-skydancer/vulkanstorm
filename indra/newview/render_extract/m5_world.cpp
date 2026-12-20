// SPDX-License-Identifier: GPL-3.0-or-later
#include "../llviewerprecompiledheaders.h"
#include "m5_world.h"

#include "../lldrawable.h"
#include "../lldrawpool.h"
#include "../llfetchedgltfmaterial.h"
#include "../llspatialpartition.h"
#include "../llviewerdisplay.h"
#include "../llviewerregion.h"
#include "../llviewertexture.h"
#include "../llvoavatar.h"
#include "../llvovolume.h"
#include "../llworld.h"
#include "../pipeline.h"
#include "llimagegl.h"
#include "llmaterial.h"
#include "llvertexbuffer.h"
#include "../../../experiments/llrender/adapters/live_world.h"
#include "../../../experiments/llrender/adapters/input_diagnostics.h"

#include <glm/gtc/type_ptr.hpp>
#include <sstream>
#include <unordered_map>

namespace render_extract::m5
{
namespace
{
namespace live = render::live;
namespace diag = render::input_diagnostics;
using diag::LampIssue;
using live::Index;
using live::none;
using render::scene::index;
using render::scene::Family;

// Only the primary, non-blended maps. A glow or post-bump pass would
// count a surface twice. The rigged map immediately follows each base
// map by LLRenderPass contract. Grass has no rigged variant.
using P = LLRenderPass;
struct Source { U32 pass; bool mask; };
constexpr Source sources[] = {
    {P::PASS_SIMPLE,false}, {P::PASS_GRASS,true}, {P::PASS_FULLBRIGHT,false},
    {P::PASS_FULLBRIGHT_SHINY,false}, {P::PASS_SHINY,false}, {P::PASS_BUMP,false},
    {P::PASS_MATERIAL,false}, {P::PASS_MATERIAL_ALPHA_MASK,true}, {P::PASS_MATERIAL_ALPHA_EMISSIVE,false},
    {P::PASS_SPECMAP,false}, {P::PASS_SPECMAP_MASK,true}, {P::PASS_SPECMAP_EMISSIVE,false},
    {P::PASS_NORMMAP,false}, {P::PASS_NORMMAP_MASK,true}, {P::PASS_NORMMAP_EMISSIVE,false},
    {P::PASS_NORMSPEC,false}, {P::PASS_NORMSPEC_MASK,true}, {P::PASS_NORMSPEC_EMISSIVE,false},
    {P::PASS_ALPHA_MASK,true}, {P::PASS_FULLBRIGHT_ALPHA_MASK,true},
    {P::PASS_GLTF_PBR,false}, {P::PASS_GLTF_PBR_ALPHA_MASK,true}
};

struct Capture
{
    live::Inputs data;
    WorldStats stats;
    diag::Lamps observations;
    bool captureRange{};
    Index regionMatrices{};
    std::vector<live::Mirror> mirrors;
    // Transient lookup keys. None crosses the immutable publication boundary.
    std::unordered_map<const LLVertexBuffer*,Index> buffers;
    std::unordered_map<const LLMatrix4*,Index> matrices, attachments;
    std::unordered_map<const LLViewerTexture*,Index> textures;
    std::unordered_map<const LLVOAvatar*,Index> actors;
    std::map<std::pair<Index,U64>,Index> poses;
    std::unordered_map<const LLDrawable*,Index> lamps;
    std::map<LLUUID,Index> cookies;

    Index buffer(const LLVertexBuffer* vb)
    {
        if (!vb) return none;
        auto [it,added] = buffers.try_emplace(vb,index(data.buffers.size()));
        if (added)
        {
            const auto count = vb->getNumIndices(), bytes = vb->getIndicesSize();
            const auto stride = count && bytes%count==0 ? bytes/count : 0u;
            // LLFace uses a CPU mirror with 16-byte positions and U16 indices.
            // Direct glTF primitives upload U32 indices and can bypass it.
            const auto vertices = vb->getNumVerts();
            const bool readable = count && vertices && bytes==std::size_t(count)*sizeof(U16) &&
                vb->hasDataType(LLVertexBuffer::TYPE_VERTEX) && !vb->hasDataType(LLVertexBuffer::TYPE_JOINT) &&
                !vb->hasDataType(LLVertexBuffer::TYPE_WEIGHT) && !vb->hasDataType(LLVertexBuffer::TYPE_WEIGHT4) &&
                vb->getOffset(LLVertexBuffer::TYPE_VERTEX)+sizeof(live::Vec4)*vertices<=vb->getSize() &&
                vb->getMappedData() && vb->getMappedIndices();
            data.buffers.push_back({vertices,count,vb->getTypeMask(),stride,readable});
            if (captureRange)
            {
                auto& mirror = mirrors.emplace_back();
                if (readable)
                {
                    const auto* start = vb->getMappedData()+vb->getOffset(LLVertexBuffer::TYPE_VERTEX);
                    mirror.positions = {reinterpret_cast<const std::byte*>(start),sizeof(live::Vec4)*vertices};
                    mirror.elements = {reinterpret_cast<const U16*>(vb->getMappedIndices()),count};
                }
            }
        }
        return it->second;
    }

    Index matrix(const LLMatrix4* m)
    {
        if (!m) return none;
        auto [it,added] = matrices.try_emplace(m,index(data.matrices.size()));
        if (added)
        {
            auto& out = data.matrices.emplace_back();
            std::memcpy(out.data(),m->mMatrix,sizeof(m->mMatrix));
        }
        return it->second;
    }

    Index texture(const LLViewerTexture* t)
    {
        if (!t) return none;
        auto [it,added] = textures.try_emplace(t,index(data.textures.size()));
        if (added)
        {
            auto& out = data.textures.emplace_back();
            out.digest = t->getID().getDigest64();
            if (t->hasGLTexture())
            {
                const auto* gl = t->getGLTexture();
                out.name = gl->getTexName();
                // Workers may be mutating the next image before its name
                // is published. Only the name and display-local slot are
                // usable as binding observations during threaded upload.
                if (!LLImageGLThread::sEnabledTextures && !LLImageGLThread::sEnabledMedia)
                {
                    out.metadata = true;
                    out.mip = gl->getDiscardLevel();
                    out.width = Index(gl->getCurrentWidth());
                    out.height = Index(gl->getCurrentHeight());
                    out.format = gl->getPrimaryFormat();
                    out.address = Index(gl->getAddressMode());
                    out.filter = Index(gl->getFilteringOption());
                    out.mipmaps = gl->getUseMipMaps();
                }
            }
        }
        return it->second;
    }

    void material(live::Draw& d,const LLDrawInfo& src)
    {
        auto& m = d.material;
        m.digest = src.mMaterialID.getDigest64();
        m.fullbright = src.mFullbright;
        m.flags = src.mDiffuseAlphaMode | (Index(src.mBump)<<8) | (Index(src.mShiny)<<16) |
                  (Index(src.mHasGlow)<<24);
        m.environment = src.mEnvIntensity;
        std::copy_n(src.mSpecColor.mV,4,m.specular.begin());
        m.cutoff = src.mAlphaMaskCutoff;
        m.matrices = {matrix(src.mTextureMatrix.get()),matrix(src.mNormalMapMatrix),matrix(src.mSpecularMapMatrix)};
        m.texture[0] = texture(src.mTexture.get());
        if (const auto* gltf = src.mGLTFMaterial.get())
        {
            m.family = Family::pbr;
            m.texture[1] = texture(gltf->mBaseColorTexture.get());
            m.texture[2] = texture(gltf->mNormalTexture.get());
            m.texture[3] = texture(gltf->mMetallicRoughnessTexture.get());
            m.texture[4] = texture(gltf->mEmissiveTexture.get());
            m.twoSided = gltf->mDoubleSided;
            m.cutoff = gltf->mAlphaCutoff;
            m.metallic = gltf->mMetallicFactor;
            m.roughness = gltf->mRoughnessFactor;
            std::copy_n(gltf->mBaseColor.mV,4,m.base.begin());
            std::copy_n(gltf->mEmissiveColor.mV,3,m.emissive.begin());
            for (std::size_t i=0;i<m.uv.size();++i)
            {
                const auto& t = gltf->mTextureTransform[i];
                m.uv[i] = {t.mOffset.mV[0],t.mOffset.mV[1],t.mScale.mV[0],t.mScale.mV[1],t.mRotation};
            }
        }
        else if (src.mMaterial)
        {
            m.family = Family::material;
            if (src.mShaderMask<16) m.program = src.mShaderMask | (d.rigged ? 16u : 0u);
            m.texture[2] = texture(src.mNormalMap.get());
            m.texture[3] = texture(src.mSpecularMap.get());
        }
        d.indexedTextures = {index(data.textureSlots.size()),index(src.mTextureList.size())};
        for (const auto& t:src.mTextureList) data.textureSlots.push_back(texture(t.get()));
    }

    Index actor(const LLVOAvatar* avatar)
    {
        if (!avatar || avatar->isDead()) return none;
        return actors.try_emplace(avatar,index(actors.size())).first->second;
    }

    Index pose(Index id,const LLVOAvatar* avatar,const LLMeshSkinInfo* skin)
    {
        if (id==none || !skin) return none;
        const auto key = std::make_pair(id,skin->mHash);
        if (auto i=poses.find(key);i!=poses.end()) return i->second;
        // The visible pass has already populated the exact GL palette.
        // Do not call updateSkinInfoMatrixPalette or use an older pose.
        const auto i = avatar->mMatrixPaletteCache.find(skin->mHash);
        if (i==avatar->mMatrixPaletteCache.end()) return none;
        const auto& entry = i->second;
        const auto& rows = entry.mGLMp;
        if (entry.mFrame!=data.frame || rows.empty() || rows.size()!=12*entry.mMatrixPalette.size()) return none;
        const auto slot = index(data.poses.size());
        data.poses.push_back({id,skin->mHash,entry.mFrame,{index(data.palette.size()),index(rows.size())}});
        data.palette.insert(data.palette.end(),rows.begin(),rows.end());
        poses.emplace(key,slot);
        return slot;
    }

    void draw(const LLDrawInfo& src,U32 pass,bool mask,bool rigged)
    {
        const auto* vb = src.mVertexBuffer.get();
        auto& d = data.draws.emplace_back();
        d.pass = pass;
        d.buffer = buffer(vb);
        d.low = src.mStart;
        d.high = src.mEnd;
        d.range = {src.mOffset,src.mCount};
        d.model = matrix(src.mModelMatrix);
        d.material.mask = mask;
        d.rigged = rigged;
        if (rigged)
        {
            const auto* avatar = src.mAvatar.get();
            d.actor = actor(avatar);
            d.control = d.actor!=none && avatar->isControlAvatar();
            d.attached = d.actor!=none && !d.control;
            d.pose = pose(d.actor,avatar,src.mSkinInfo.get());
        }
        else if (auto i=attachments.find(src.mModelMatrix);i!=attachments.end())
        {
            d.actor = i->second;
            d.attached = true;
        }
        d.staticWorld = d.model<regionMatrices && !rigged && !d.attached && !src.mAvatar && !src.mSkinInfo;
        material(d,src);
        ++stats.draws;
        stats.indices += d.range.count;
        stats.masked += mask;
        stats.pbr += d.material.family==Family::pbr;
        stats.rigged += rigged;
        stats.attachments += d.attached;
    }

    void geometry(std::uint64_t display,LLCullResult& result)
    {
        data.display = display;
        data.frame = gFrameCount;
        data.width = gPipeline.mRT->deferredScreen.getWidth();
        data.height = gPipeline.mRT->deferredScreen.getHeight();
        const auto view = get_current_modelview(), projection = get_current_projection();
        std::copy_n(glm::value_ptr(view),16,data.view.begin());
        std::copy_n(glm::value_ptr(projection),16,data.projection.begin());
        // registerFace uses region matrix pointers for inactive world
        // geometry only. Intern them first so the prefix is an identity
        // test. An active transform with equal values never qualifies.
        if (const auto* world=LLWorld::getInstance())
            for (const auto* region:world->getRegionList())
                if (region) matrix(&region->mRenderMatrix);
        regionMatrices = index(data.matrices.size());
        // Rigid linksets normally share their visible root's world matrix.
        // Animated children with their own matrix remain unclassified.
        for (auto i=result.beginVisibleBridge();i!=result.endVisibleBridge();++i)
        {
            if (!*i || (*i)->isDead()) continue;
            const auto* root = (*i)->mDrawable;
            if (!root || root->isDead()) continue;
            const auto* v = root->getVOVolume();
            if (v && !v->isDead() && v->isAttachment())
                attachments.emplace(&root->getWorldMatrix(),actor(v->getAvatar()));
        }
        std::size_t count = 0;
        for (const auto& source:sources)
        {
            const auto base = source.pass;
            count += result.getRenderMapSize(base);
            if (base!=P::PASS_GRASS) count += result.getRenderMapSize(base+1);
        }
        data.draws.reserve(count);
        data.solid.draws.reserve(count);
        for (auto [base,mask]:sources)
        {
            const U32 last = base==P::PASS_GRASS ? base : base+1;
            for (U32 pass=base;pass<=last;++pass)
            {
                const auto end = result.endRenderMap(pass);
                for (auto i=result.beginRenderMap(pass);i!=end;++i)
                    if (*i) draw(**i,pass,mask,pass!=base);
            }
        }
        if (captureRange)
        {
            data.captureGeometry(mirrors);
            mirrors.clear();
        }
    }

    LampIssue lamp(Path path,LLDrawable* drawable,const float* centre,float radius,const float* linear,float falloff)
    {
        if (unsigned(path)>=unsigned(Path::Count)) return LampIssue::path;
        const auto* volume = drawable && !drawable->isDead() ? drawable->getVOVolume() : nullptr;
        if (!volume || volume->isDead()) return LampIssue::object;
        if (!centre || !linear) return LampIssue::input;
        if (!render::scene::finite(falloff)) return LampIssue::falloff;
        live::Light l;
        l.path = live::Path(path);
        l.attached = volume->isAttachment();
        std::copy_n(centre,3,l.centre.begin());
        std::copy_n(linear,3,l.colour.begin());
        for (float x:l.colour) if (!render::scene::finite(x)) return LampIssue::colour;
        l.radius = radius; // includes the viewer's 1.5 multiplier
        l.falloff = falloff;
        auto& p = l.projection;
        std::copy_n(centre,3,p.apex.begin());
        p.farDepth = radius;
        if (l.projector())
        {
            std::copy_n(volume->getSpotLightParams().mV,3,l.params.begin());
            std::copy_n(volume->getScale().mV,3,l.scale.begin());
            const auto issue=diag::projectorIssue(l.params,l.scale);
            if (issue!=LampIssue::valid) return issue;
            const auto rotation = volume->getRenderRotation();
            const auto axis = [&](LLVector3 v) -> render::light_work::Vector {
                v *= rotation;
                return {v.mV[0],v.mV[1],v.mV[2]};
            };
            p.right = axis({1,0,0});
            p.up = axis({0,1,0});
            p.forward = axis({0,0,-1});
            p.tanY = std::tan(.5*l.params[0]);
            p.tanX = p.tanY*l.scale[0]/l.scale[1];
            const double dist = .5*l.scale[1]/p.tanY;
            for (unsigned k=0;k<3;++k) p.apex[k] += p.forward[k]*(.5*l.scale[2]-dist);
            p.nearDepth = dist+.01;
            if (std::max(p.tanX,p.tanY)>1.05) p.nearDepth = std::max(.05,p.nearDepth);
            p.farDepth += dist;
            l.cookie = cookies.try_emplace(volume->getLightTextureID(),index(cookies.size())).first->second;
        }
        const auto layout=render::light_work::inspectLayout(l.projector(),p);
        if (layout.issue!=render::light_work::ProjectionIssue::valid) return diag::projectionIssue(layout.issue);
        l.faces = layout.faces;
        l.object = lamps.try_emplace(drawable,index(lamps.size())).first->second;
        data.lights.push_back(l);
        ++stats.lights;
        stats.projectors += l.projector();
        stats.faces += std::popcount(l.faces);
        return LampIssue::valid;
    }
};

thread_local std::unique_ptr<Capture> current;
// Same display owner as current. Canceled snapshots never enter the totals.
thread_local diag::Lamps lampTotals;

void reportLamps(const char* phase) noexcept
{
    try
    {
        std::ostringstream reasons;
        for (unsigned i=0;i<lampTotals.byIssue.size();++i)
            reasons << ' ' << diag::lampNames[i] << '=' << lampTotals.byIssue[i];
        LL_INFOS("Window") << "M5 lamp inputs " << phase << " frames=" << lampTotals.frames
            << " affected=" << lampTotals.affected << " rejected=" << lampTotals.rejected
            << " rejected_spots=" << lampTotals.rejectedSpots << " rejected_points=" << lampTotals.rejectedPoints
            << reasons.str() << LL_ENDL;
    }
    catch (...) {} // Logging cannot discard a completed world packet.
}
}

void beginWorld(std::uint64_t display,LLCullResult& result,bool captureRange) noexcept
{
    current.reset();
    try
    {
        auto capture = std::make_unique<Capture>();
        capture->captureRange = captureRange;
        capture->geometry(display,result);
        current = std::move(capture);
    }
    catch (...) {} // never interfere with the viewer if snapshot allocation fails
}

void worldLamp(Path path,LLDrawable* drawable,const float* centre,float radius,
               const float* linear,float falloff) noexcept
{
    if (!current) return;
    LampIssue issue=LampIssue::other;
    try { issue=current->lamp(path,drawable,centre,radius,linear,falloff); }
    catch (const std::invalid_argument&) {} // Preserve the catch-all rejection if a new guard throws.
    catch (...) { current.reset(); return; }
    current->observations.observe(issue,path==Path::SpotBox || path==Path::SpotScreen);
    current->stats.rejected+=issue!=LampIssue::valid;
}

std::shared_ptr<const WorldFrame> endWorld() noexcept
{
    auto capture = std::move(current);
    if (!capture) return {};
    try
    {
        auto& data = capture->data;
        data.compile();
        auto& stats = capture->stats;
        stats.poses = data.poses.size();
        stats.poseFloats = data.palette.size();
        stats.pending = data.pending.size();
        stats.batches = data.solid.batches.size();
        stats.packets = data.packets.size();
        auto result=std::make_shared<const WorldFrame>(WorldFrame{data.display,stats,
            std::make_shared<const live::Inputs>(std::move(data))});
        lampTotals.publish(capture->observations);
        if (lampTotals.frames%300==0 || (stats.rejected && lampTotals.affected==1))
            reportLamps("progress");
        return result;
    }
    catch (...) { return {}; }
}

void cancelWorld() noexcept { current.reset(); }

void stopLampDiagnostics() noexcept
{
    if (lampTotals.frames) reportLamps("closed");
    lampTotals={};
}
}
