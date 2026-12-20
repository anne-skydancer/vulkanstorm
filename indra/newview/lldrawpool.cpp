/**
 * @file lldrawpool.cpp
 * @brief LLDrawPool class implementation
 *
 * $LicenseInfo:firstyear=2002&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2010, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

#include "llviewerprecompiledheaders.h"

#include "lldrawpool.h"
#include "llrender.h"
#include "llfasttimer.h"
#include "llviewercontrol.h"

#include "lldrawable.h"
#include "lldrawpoolalpha.h"
#include "lldrawpoolavatar.h"
#include "lldrawpoolbump.h"
#include "lldrawpoolmaterials.h"
#include "lldrawpoolpbropaque.h"
#include "lldrawpoolsimple.h"
#include "lldrawpoolsky.h"
#include "lldrawpooltree.h"
#include "lldrawpoolterrain.h"
#include "lldrawpoolwater.h"
#include "lldrawpoolwaterexclusion.h"
#include "llface.h"
#include "llviewerobjectlist.h" // For debug listing.
#include "pipeline.h"
#include "llspatialpartition.h"
#include "llviewercamera.h"
#include "lldrawpoolwlsky.h"
#include "llglslshader.h"
#include "llglcommonfunc.h"
#include "llvoavatar.h"
#include "llviewershadermgr.h"
#include "llskinpalettessbo.h"
#include "llriggedrevision.h"
#include "llshadowreuse.h"
#include "llviewerjointattachment.h"
#include "llvoavatarself.h"
#include "render_extract/whole_avatar.h"
#include "render_extract/m5_sun_draw.h"
#include "render_extract/m5_display.h"
#include "render_extract/m5_opaque.h"
#include "llmeshsupply.h"
#include "llcompositeowner.h"
#include "llviewerregion.h"
#include "llworld.h"
#include <algorithm>
#include <cstdint>

bool render_extract::wholeOwned(const LLDrawInfo& info)
{
    if (!wholeActive() || LLPipeline::sRenderingHUDs || !isAgentAvatarValid()) return false;
    if (const LLVOAvatar* avatar = info.mAvatar.get())
    {
        // A worn animated mesh uses its own control avatar for skinning.
        return avatar == gAgentAvatarp.get() || avatar->getAttachedAvatar() == gAgentAvatarp.get();
    }

    // LLVolumeGeometryManager::registerFace coalesces rigid faces only
    // when the model-matrix pointers agree. setupDrawable makes attached
    // roots active. Ordinary children use the root's matrix and animated
    // children use their own. Never identify a wearer by a shared region
    // matrix, a matching matrix value, an asset or a texture.
    const LLMatrix4* model = info.mModelMatrix;
    if (!model) return false;
    // Only the armed display thread reaches here. Its draw lists and
    // attachment transforms are stable during submission. Build once per
    // display, with numeric identities only. No GL or object references
    // survive a draw. Rebuild before any lookup on the next display.
    thread_local U64 display = ~U64(0);
    thread_local std::vector<std::uintptr_t> models;
    if (display != gFrameCount)
    {
        models.clear();
        for (const auto& entry : gAgentAvatarp->mAttachmentPoints)
        {
            const auto* point = entry.second;
            if (!point || point->getIsHUDAttachment()) continue;
            for (const auto& root : point->mAttachedObjects)
            {
                if (!root || root->isDead() || root->mDrawable.isNull() ||
                    root->mDrawable->isDead() || !root->mDrawable->isActive()) continue;
                models.push_back(reinterpret_cast<std::uintptr_t>(&root->mDrawable->getWorldMatrix()));
                for (const auto& child : root->getChildren())
                {
                    if (!child || child->isDead() || child->mDrawable.isNull()) continue;
                    const auto* drawable = child->mDrawable.get();
                    if (!drawable->isDead() && drawable->isState(LLDrawable::ANIMATED_CHILD))
                        models.push_back(reinterpret_cast<std::uintptr_t>(&drawable->getWorldMatrix()));
                }
            }
        }
        std::sort(models.begin(),models.end());
        display = gFrameCount;
    }
    return std::binary_search(models.begin(),models.end(),reinterpret_cast<std::uintptr_t>(model));
}

// Only the active dynamic lamp draw can narrow its submitted index stream.
// Preserve the original material, winding, index base, palette and program.
template<class Emit>
static void shadowRanges(const LLDrawInfo& params, Emit emit)
{
    const auto* draw=llshadowreuse::Draw::current;
    if (!draw || !params.mAvatar || !params.mSkinInfo)
        return emit(params.mOffset,params.mCount);

    static_assert(LL_MAX_JOINTS_PER_MESH_OBJECT==llshadowranges::maxJoints);
    auto* vb=params.mVertexBuffer.get();
    const auto& palettes=params.mAvatar->mMatrixPaletteCache;
    const auto it=palettes.find(params.mSkinInfo->mHash);
    const auto* mpc=it==palettes.end() ? nullptr : &it->second;
    const bool ready=mpc && draw->palette==mpc && mpc->mFrame==gFrameCount &&
        draw->shader==LLGLSLShader::sCurBoundShaderPtr && !params.mModelMatrix &&
        mpc->mGLMp.size()==12*mpc->mMatrixPalette.size() &&
        params.mOffset<=vb->getNumIndices() && params.mCount<=vb->getNumIndices()-params.mOffset &&
        vb->getMappedData() && vb->getMappedIndices();
    const auto rev=ready ? llriggedrevision::current(vb) : 0;
    const auto stream=[&](LLVertexBuffer::AttributeType type) {
        return rev ? reinterpret_cast<const float*>(vb->getMappedData()+vb->getOffset(type)) : nullptr;
    };
    llshadowreuse::Overlay::current->select(rev,params.mOffset,params.mCount,vb->getNumVerts(),
        stream(LLVertexBuffer::TYPE_VERTEX),stream(LLVertexBuffer::TYPE_WEIGHT4),
        reinterpret_cast<const U16*>(vb->getMappedIndices()),rev ? mpc->mGLMp.data() : nullptr,
        rev ? U32(mpc->mMatrixPalette.size()) : 0,draw->face,emit);
}

// LLVolumeGeometryManager::registerFace selects a region matrix only for
// inactive world geometry. Active objects (including worn roots and their
// children) use drawable matrices. Identity by *value* would admit attachments.
static bool staticVolume(const LLDrawInfo& info)
{
    if (!llcompositeowner::active() || LLPipeline::sRenderingHUDs ||
        info.mAvatar || info.mSkinInfo || !info.mModelMatrix) return false;
    const auto* world=LLWorld::getInstance();
    if (!world) return false;
    for (const auto* region : world->getRegionList())
        if (region && info.mModelMatrix==&region->mRenderMatrix) return true;
    return false;
}

static void drawSurface(LLDrawInfo& params)
{
    const llcompositeowner::Claim owner(staticVolume(params));
    render_extract::wholeDraw(render_extract::wholeOwned(params), [&] {
        shadowRanges(params,[&](U32 offset,U32 count) {
            params.mVertexBuffer->drawRange(LLRender::TRIANGLES,params.mStart,params.mEnd,count,offset);
        });
    });
}

static void drawTexturedSurface(LLDrawInfo& params,render_extract::m5::Surface family)
{
    if (render_extract::m5::inGBuffer() && !llshadowreuse::Draw::current &&
        !(render_extract::wholeActive() && render_extract::wholeOwned(params)))
    {
        if (family==render_extract::m5::Surface::simple)
        {
            auto* program=LLGLSLShader::sCurBoundShaderPtr;
            if (program==&gDeferredDiffuseAlphaMaskProgram ||
                program==gDeferredDiffuseAlphaMaskProgram.mRiggedVariant ||
                program==&gDeferredNonIndexedDiffuseAlphaMaskProgram)
                family=render_extract::m5::Surface::mask;
        }
        const llcompositeowner::Claim owner(staticVolume(params));
        if (render_extract::m5::submitOpaque(params,family)) return;
    }
    params.mVertexBuffer->setBuffer();
    drawSurface(params);
}

S32 LLDrawPool::sNumDrawPools = 0;

//=============================
// Draw Pool Implementation
//=============================
LLDrawPool *LLDrawPool::createPool(const U32 type, LLViewerTexture *tex0)
{
    LLDrawPool *poolp = NULL;
    switch (type)
    {
    case POOL_SIMPLE:
        poolp = new LLDrawPoolSimple();
        break;
    case POOL_GRASS:
        poolp = new LLDrawPoolGrass();
        break;
    case POOL_ALPHA_MASK:
        poolp = new LLDrawPoolAlphaMask();
        break;
    case POOL_FULLBRIGHT_ALPHA_MASK:
        poolp = new LLDrawPoolFullbrightAlphaMask();
        break;
    case POOL_FULLBRIGHT:
        poolp = new LLDrawPoolFullbright();
        break;
    case POOL_GLOW:
        poolp = new LLDrawPoolGlow();
        break;
    case POOL_ALPHA_PRE_WATER:
        poolp = new LLDrawPoolAlpha(LLDrawPool::POOL_ALPHA_PRE_WATER);
        break;
    case POOL_ALPHA_POST_WATER:
        poolp = new LLDrawPoolAlpha(LLDrawPool::POOL_ALPHA_POST_WATER);
        break;
    case POOL_AVATAR:
    case POOL_CONTROL_AV:
        poolp = new LLDrawPoolAvatar(type);
        break;
    case POOL_TREE:
        poolp = new LLDrawPoolTree(tex0);
        break;
    case POOL_TERRAIN:
        poolp = new LLDrawPoolTerrain(tex0);
        break;
    case POOL_SKY:
        poolp = new LLDrawPoolSky();
        break;
    case POOL_VOIDWATER:
    case POOL_WATER:
        poolp = new LLDrawPoolWater();
        break;
    case POOL_BUMP:
        poolp = new LLDrawPoolBump();
        break;
    case POOL_MATERIALS:
        poolp = new LLDrawPoolMaterials();
        break;
    case POOL_WL_SKY:
        poolp = new LLDrawPoolWLSky();
        break;
    case POOL_GLTF_PBR:
        poolp = new LLDrawPoolGLTFPBR();
        break;
    case POOL_GLTF_PBR_ALPHA_MASK:
        poolp = new LLDrawPoolGLTFPBR(LLDrawPool::POOL_GLTF_PBR_ALPHA_MASK);
        break;
    case POOL_WATEREXCLUSION:
        poolp = new LLDrawPoolWaterExclusion();
        break;
    default:
        LL_ERRS() << "Unknown draw pool type!" << LL_ENDL;
        return NULL;
    }

    llassert(poolp->mType == type);
    return poolp;
}

LLDrawPool::LLDrawPool(const U32 type)
{
    mType = type;
    sNumDrawPools++;
    mId = sNumDrawPools;
    mShaderLevel = 0;
    mSkipRender = false;
}

LLDrawPool::~LLDrawPool()
{

}

LLViewerTexture *LLDrawPool::getDebugTexture()
{
    return NULL;
}

//virtual
void LLDrawPool::beginRenderPass( S32 pass )
{
}

//virtual
S32  LLDrawPool::getNumPasses()
{
    return 1;
}

//virtual
void LLDrawPool::beginDeferredPass(S32 pass)
{

}

//virtual
void LLDrawPool::endDeferredPass(S32 pass)
{

}

//virtual
S32 LLDrawPool::getNumDeferredPasses()
{
    return 0;
}

//virtual
void LLDrawPool::renderDeferred(S32 pass)
{

}

//virtual
void LLDrawPool::beginPostDeferredPass(S32 pass)
{

}

//virtual
void LLDrawPool::endPostDeferredPass(S32 pass)
{

}

//virtual
S32 LLDrawPool::getNumPostDeferredPasses()
{
    return 0;
}

//virtual
void LLDrawPool::renderPostDeferred(S32 pass)
{

}

//virtual
void LLDrawPool::endRenderPass( S32 pass )
{
    //make sure channel 0 is active channel
    gGL.getTexUnit(0)->activate();
}

//virtual
void LLDrawPool::beginShadowPass(S32 pass)
{

}

//virtual
void LLDrawPool::endShadowPass(S32 pass)
{

}

//virtual
S32 LLDrawPool::getNumShadowPasses()
{
    return 0;
}

//virtual
void LLDrawPool::renderShadow(S32 pass)
{

}

//=============================
// Face Pool Implementation
//=============================
LLFacePool::LLFacePool(const U32 type)
: LLDrawPool(type)
{
    resetDrawOrders();
}

LLFacePool::~LLFacePool()
{
    destroy();
}

void LLFacePool::destroy()
{
    if (!mReferences.empty())
    {
        LL_INFOS() << mReferences.size() << " references left on deletion of draw pool!" << LL_ENDL;
    }
}

void LLFacePool::dirtyTextures(const std::set<LLViewerFetchedTexture*>& textures)
{
}

void LLFacePool::enqueue(LLFace* facep)
{
    mDrawFace.push_back(facep);
}

// virtual
bool LLFacePool::addFace(LLFace *facep)
{
    addFaceReference(facep);
    return true;
}

// virtual
bool LLFacePool::removeFace(LLFace *facep)
{
    removeFaceReference(facep);

    vector_replace_with_last(mDrawFace, facep);

    return true;
}

// Not absolutely sure if we should be resetting all of the chained pools as well - djs
void LLFacePool::resetDrawOrders()
{
    mDrawFace.resize(0);
}

LLViewerTexture *LLFacePool::getTexture()
{
    return NULL;
}

void LLFacePool::removeFaceReference(LLFace *facep)
{
    if (facep->getReferenceIndex() != -1)
    {
        if (facep->getReferenceIndex() != (S32)mReferences.size())
        {
            LLFace *back = mReferences.back();
            mReferences[facep->getReferenceIndex()] = back;
            back->setReferenceIndex(facep->getReferenceIndex());
        }
        mReferences.pop_back();
    }
    facep->setReferenceIndex(-1);
}

void LLFacePool::addFaceReference(LLFace *facep)
{
    if (-1 == facep->getReferenceIndex())
    {
        facep->setReferenceIndex(static_cast<S32>(mReferences.size()));
        mReferences.push_back(facep);
    }
}

void LLFacePool::pushFaceGeometry()
{
    for (LLFace* const& face : mDrawFace)
    {
        face->renderIndexed();
    }
}

bool LLFacePool::verify() const
{
    bool ok = true;

    for (std::vector<LLFace*>::const_iterator iter = mDrawFace.begin();
         iter != mDrawFace.end(); iter++)
    {
        const LLFace* facep = *iter;
        if (facep->getPool() != this)
        {
            LL_INFOS() << "Face in wrong pool!" << LL_ENDL;
            facep->printDebugInfo();
            ok = false;
        }
        else if (!facep->verify())
        {
            ok = false;
        }
    }

    return ok;
}

void LLFacePool::printDebugInfo() const
{
    LL_INFOS() << "Pool " << this << " Type: " << getType() << LL_ENDL;
}

bool LLFacePool::LLOverrideFaceColor::sOverrideFaceColor = false;

void LLFacePool::LLOverrideFaceColor::setColor(const LLColor4& color)
{
    gGL.diffuseColor4fv(color.mV);
}

void LLFacePool::LLOverrideFaceColor::setColor(const LLColor4U& color)
{
    glColor4ubv(color.mV);
}

void LLFacePool::LLOverrideFaceColor::setColor(F32 r, F32 g, F32 b, F32 a)
{
    gGL.diffuseColor4f(r,g,b,a);
}


//=============================
// Render Pass Implementation
//=============================
LLRenderPass::LLRenderPass(const U32 type)
: LLDrawPool(type)
{

}

LLRenderPass::~LLRenderPass()
{

}

void LLRenderPass::renderGroup(LLSpatialGroup* group, U32 type, bool texture)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    LLSpatialGroup::drawmap_elem_t& draw_info = group->mDrawMap[type];

    for (LLSpatialGroup::drawmap_elem_t::iterator k = draw_info.begin(); k != draw_info.end(); ++k)
    {
        LLDrawInfo *pparams = *k;
        if (pparams)
        {
            pushBatch(*pparams, texture);
        }
    }
}

void LLRenderPass::renderRiggedGroup(LLSpatialGroup* group, U32 type, bool texture)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    LLSpatialGroup::drawmap_elem_t& draw_info = group->mDrawMap[type];
    const LLVOAvatar* lastAvatar = nullptr;
    U64 lastMeshId = 0;
    bool skipLastSkin = false;

    for (LLSpatialGroup::drawmap_elem_t::iterator k = draw_info.begin(); k != draw_info.end(); ++k)
    {
        LLDrawInfo* pparams = *k;
        if (pparams)
        {
            if (uploadMatrixPalette(pparams->mAvatar, pparams->mSkinInfo, lastAvatar, lastMeshId, skipLastSkin))
            {
                pushBatch(*pparams, texture);
            }
        }
    }
}

void LLRenderPass::pushBatches(U32 type, bool texture, bool batch_textures)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    if (texture)
    {
        auto* begin = gPipeline.beginRenderMap(type);
        auto* end = gPipeline.endRenderMap(type);
        for (LLCullResult::drawinfo_iterator i = begin; i != end; )
        {
            LLDrawInfo* pparams = *i;
            LLCullResult::increment_iterator(i, end);

            pushBatch(*pparams, texture, batch_textures);
        }
    }
    else
    {
        pushUntexturedBatches(type);
    }
}

void LLRenderPass::pushUntexturedBatches(U32 type, render_extract::m5::SunClaims* drawn)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);

    if (!LLVertexBuffer::supportsMultiDrawIndirect())
    {
        for (LLCullResult::drawinfo_iterator i = begin; i != end; )
        {
            LLDrawInfo* pparams = *i;
            LLCullResult::increment_iterator(i, end);

            if (!drawn || !drawn->take(pparams)) pushUntexturedBatch(*pparams);
        }
        return;
    }

    // Consecutive untextured draws can share a page and a model matrix.
    // The existing per-buffer path handles every other source.
    thread_local std::vector<LLVertexBuffer::DrawElementsIndirectCommand> cmds;
    cmds.clear();

    LLVertexBuffer* run_vb = nullptr;
    const LLMatrix4* run_matrix = nullptr;
    const LLDrawInfo* run_first = nullptr;
    bool run_static = false;
    const llmesh::Volume* page = nullptr;
    LLDrawInfo* members[64];
    render_extract::m5::VolumeDraw physical[64];
    U32 first_start = 0;
    U32 first_end = 0;

    auto flush_run = [&]()
    {
        if (cmds.empty())
        {
            return;
        }
        applyModelMatrix(run_matrix);
        run_vb->setBuffer();
        // This unrigged run has a single model matrix.
        const llcompositeowner::Claim owner(run_static);
        render_extract::wholeDraw(render_extract::wholeOwned(*run_first), [&] {
            if (page && cmds.size()>1)
            {
                gGL.syncMatrices();
                if (!render_extract::m5::submitVolumes(physical,U32(cmds.size()),2))
                {
                    // Ring pressure never drops geometry. The commands in
                    // cmds are still local to their original publications.
                    for (size_t j=0;j<cmds.size();++j)
                    {
                        auto& d=*members[j];
                        d.mVertexBuffer->setBuffer();
                        d.mVertexBuffer->drawRangeFast(LLRender::TRIANGLES,d.mStart,d.mEnd,cmds[j].count,cmds[j].firstIndex);
                    }
                }
                return;
            }
            if (cmds.size() == 1)
                run_vb->drawRange(LLRender::TRIANGLES, first_start, first_end, cmds[0].count, cmds[0].firstIndex);
            else
                run_vb->multiDrawElementsIndirect(LLRender::TRIANGLES, cmds.data(), (U32)cmds.size());
        });
        cmds.clear();
        run_vb = nullptr;
    };

    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LLDrawInfo* pparams = *i;
        LLCullResult::increment_iterator(i, end);

        if (!pparams->mCount || (drawn && drawn->take(pparams)))
        {
            continue;
        }
        if (pparams->mVertexBuffer == nullptr)
        {
            LL_WARNS_ONCE() << "LLRenderPass::pushUntexturedBatches: params.mVertexBuffer is nullptr. drawRange skipped." << LL_ENDL;
            continue;
        }

        LLVertexBuffer* vb = pparams->mVertexBuffer.get();
        const auto* next=vb->volume();
        if (next && (render_extract::wholeActive() || pparams->mAvatar || pparams->mSkinInfo ||
                     !llmesh::active || !next->covers(*vb,llmesh::active->epoch) || pparams->mStart>pparams->mEnd ||
                     vb->elementSource().stride!=2 || !vb->publishedRevision() ||
                     pparams->mCount%3 || pparams->mEnd>=vb->getNumVerts() ||
                     U64(pparams->mOffset)+pparams->mCount>vb->getNumIndices()))
            next=nullptr;
        const bool same=page ? (next && page->vertices==next->vertices &&
                              page->indices==next->indices && cmds.size()<64) : vb==run_vb && !next;
        if (run_vb != nullptr && (!same || pparams->mModelMatrix != run_matrix))
        {
            flush_run();
        }

        if (cmds.empty())
        {
            run_vb = vb;
            run_first = pparams;
            run_matrix = pparams->mModelMatrix;
            first_start = pparams->mStart;
            first_end = pparams->mEnd;
            run_static = staticVolume(*pparams);
            page=next;
        }
        // All commands share the exact same model pointer. Fail closed if
        // any command unexpectedly carries a rig or an avatar.
        if (pparams->mAvatar || pparams->mSkinInfo) run_static = false;

        if (page)
        {
            members[cmds.size()]=pparams;
            physical[cmds.size()]={next->indexOffset/2+pparams->mOffset,pparams->mCount,next->baseVertex};
        }
        cmds.push_back({ pparams->mCount, 1u, pparams->mOffset, 0u, 0u });
    }

    flush_run();
    // </Vulkanstorm>
}

void LLRenderPass::pushRiggedBatches(U32 type, bool texture, bool batch_textures)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;

    if (texture)
    {
        const LLVOAvatar* lastAvatar = nullptr;
        U64 lastMeshId = 0;
        bool skipLastSkin = false;
        auto* begin = gPipeline.beginRenderMap(type);
        auto* end = gPipeline.endRenderMap(type);
        for (LLCullResult::drawinfo_iterator i = begin; i != end; )
        {
            LLDrawInfo* pparams = *i;
            LLCullResult::increment_iterator(i, end);

            if (uploadMatrixPalette(pparams->mAvatar, pparams->mSkinInfo, lastAvatar, lastMeshId, skipLastSkin))
            {
                pushBatch(*pparams, texture, batch_textures);
            }
        }
    }
    else
    {
        pushUntexturedRiggedBatches(type);
    }
}

void LLRenderPass::pushUntexturedRiggedBatches(U32 type)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    const LLVOAvatar* lastAvatar = nullptr;
    U64 lastMeshId = 0;
    bool skipLastSkin = false;
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);

    if (!LLVertexBuffer::supportsMultiDrawIndirect())
    {
        for (LLCullResult::drawinfo_iterator i = begin; i != end; )
        {
            LLDrawInfo* pparams = *i;
            LLCullResult::increment_iterator(i, end);

            if (uploadMatrixPalette(pparams->mAvatar, pparams->mSkinInfo, lastAvatar, lastMeshId, skipLastSkin))
            {
                pushUntexturedBatch(*pparams);
            }
        }
        return;
    }

    // <Vulkanstorm> Coalesce consecutive untextured rigged draws sharing (mVertexBuffer, mModelMatrix, mAvatar, skinHash) into MDI
    thread_local std::vector<LLVertexBuffer::DrawElementsIndirectCommand> cmds;
    cmds.clear();

    LLVertexBuffer* run_vb = nullptr;
    const LLMatrix4* run_matrix = nullptr;
    const LLVOAvatar* run_avatar = nullptr;
    const LLDrawInfo* run_first = nullptr;
    U64 run_mesh_id = 0;
    U32 first_start = 0;
    U32 first_end = 0;

    auto append = [&](const LLDrawInfo& params)
    {
        shadowRanges(params,[&](U32 offset,U32 count) {
            if (cmds.empty())
            {
                first_start=params.mStart;
                first_end=params.mEnd;
            }
            else if (const auto* draw=llshadowreuse::Draw::current;
                     draw && draw->face.meter && !params.mModelMatrix &&
                     draw->shader==LLGLSLShader::sCurBoundShaderPtr &&
                     llshadowdemand::join(cmds.back().firstIndex,cmds.back().count,offset,count,*draw->face.meter))
            {
                first_start=std::min(first_start,U32(params.mStart));
                first_end=std::max(first_end,U32(params.mEnd));
                return;
            }
            cmds.push_back({count,1u,offset,0u,0u});
        });
    };

    auto flush_run = [&]()
    {
        if (cmds.empty())
        {
            run_vb = nullptr;
            return;
        }
        applyModelMatrix(run_matrix);
        run_vb->setBuffer();
        // The rigged run also requires a single avatar and skin.
        render_extract::wholeDraw(render_extract::wholeOwned(*run_first), [&] {
            if (cmds.size() == 1)
                run_vb->drawRange(LLRender::TRIANGLES, first_start, first_end, cmds[0].count, cmds[0].firstIndex);
            else
                run_vb->multiDrawElementsIndirect(LLRender::TRIANGLES, cmds.data(), (U32)cmds.size());
        });
        cmds.clear();
        run_vb = nullptr;
    };

    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LLDrawInfo* pparams = *i;
        LLCullResult::increment_iterator(i, end);

        if (!pparams->mCount)
        {
            continue;
        }
        if (pparams->mVertexBuffer == nullptr)
        {
            LL_WARNS_ONCE() << "LLRenderPass::pushUntexturedRiggedBatches: params.mVertexBuffer is nullptr. drawRange skipped." << LL_ENDL;
            continue;
        }

        const U64 mesh_id = pparams->mSkinInfo ? pparams->mSkinInfo->mHash : 0;
        LLVertexBuffer* vb = pparams->mVertexBuffer.get();

        if (run_vb != nullptr
            && vb == run_vb
            && pparams->mModelMatrix == run_matrix
            && pparams->mAvatar == run_avatar
            && mesh_id == run_mesh_id)
        {
            append(*pparams);
            continue;
        }

        // Flush previous run before uploadMatrixPalette updates SKIN_PALETTE_OFFSET / AVATAR_MATRIX
        flush_run();

        if (uploadMatrixPalette(pparams->mAvatar, pparams->mSkinInfo, lastAvatar, lastMeshId, skipLastSkin))
        {
            run_vb = vb;
            run_matrix = pparams->mModelMatrix;
            run_avatar = pparams->mAvatar;
            run_first = pparams;
            run_mesh_id = mesh_id;
            append(*pparams);
        }
    }

    flush_run();
    // </Vulkanstorm>
}

void LLRenderPass::pushMaskBatches(U32 type, bool texture, bool batch_textures)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LLDrawInfo* pparams = *i;
        LLCullResult::increment_iterator(i, end);
        LLGLSLShader::sCurBoundShaderPtr->setMinimumAlpha(pparams->mAlphaMaskCutoff);
        pushBatch(*pparams, texture, batch_textures);
    }
}

void LLRenderPass::pushRiggedMaskBatches(U32 type, bool texture, bool batch_textures)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    const LLVOAvatar* lastAvatar = nullptr;
    U64 lastMeshId = 0;
    bool skipLastSkin = false;
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LLDrawInfo* pparams = *i;

        LLCullResult::increment_iterator(i, end);

        llassert(pparams);

        LLGLSLShader::sCurBoundShaderPtr->setMinimumAlpha(pparams->mAlphaMaskCutoff);

        if (uploadMatrixPalette(pparams->mAvatar, pparams->mSkinInfo, lastAvatar, lastMeshId, skipLastSkin))
        {
            pushBatch(*pparams, texture, batch_textures);
        }
    }
}

void LLRenderPass::applyModelMatrix(const LLDrawInfo& params)
{
    applyModelMatrix(params.mModelMatrix);
}

void LLRenderPass::applyModelMatrix(const LLMatrix4* model_matrix)
{
    if (model_matrix != gGLLastMatrix)
    {
        gGLLastMatrix = model_matrix;
        gGL.matrixMode(LLRender::MM_MODELVIEW);
        gGL.loadMatrix(gGLModelView);
        if (model_matrix)
        {
            gGL.multMatrix((GLfloat*) model_matrix->mMatrix);
        }
        gPipeline.mMatrixOpCount++;
    }
}

void LLRenderPass::pushBatch(LLDrawInfo& params, bool texture, bool batch_textures)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    llassert(texture);

    if (!params.mCount)
    {
        return;
    }

    applyModelMatrix(params);

    bool tex_setup = false;

    {
        if (batch_textures && params.mTextureList.size() > 1)
        {
            for (U32 i = 0; i < params.mTextureList.size(); ++i)
            {
                if (params.mTextureList[i].notNull())
                {
                    gGL.getTexUnit(i)->bindFast(params.mTextureList[i]);
                }
            }
        }
        else
        { //not batching textures or batch has only 1 texture -- might need a texture matrix
            if (params.mTexture.notNull())
            {
                gGL.getTexUnit(0)->bindFast(params.mTexture);
                if (params.mTextureMatrix)
                {
                    tex_setup = true;
                    gGL.getTexUnit(0)->activate();
                    gGL.matrixMode(LLRender::MM_TEXTURE);
                    gGL.loadMatrix((GLfloat*) params.mTextureMatrix->mMatrix);
                    gPipeline.mTextureMatrixOps++;
                }
            }
            else
            {
                gGL.getTexUnit(0)->unbindFast(LLTexUnit::TT_TEXTURE);
            }
        }
    }
    // <FS:Beq> FIRE-34518 bugsplat access violation - place guard on unchecked mVertexBuffer access
    if (params.mVertexBuffer == nullptr)
    {
        LL_WARNS() << "LLRenderPass::pushBatch: params.mVertexBuffer is nullptr. drawRange skipped." << LL_ENDL;
        return;
    }
    // </FS:Beq>
    drawTexturedSurface(params,render_extract::m5::Surface::simple);
    if (tex_setup)
    {
        gGL.matrixMode(LLRender::MM_TEXTURE0);
        gGL.loadIdentity();
        gGL.matrixMode(LLRender::MM_MODELVIEW);
    }
}

void LLRenderPass::pushUntexturedBatch(LLDrawInfo& params)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;

    if (!params.mCount)
    {
        return;
    }

    // <Vulkanstorm> the null-buffer guard pushBatch has
    if (params.mVertexBuffer == nullptr)
    {
        LL_WARNS_ONCE() << "LLRenderPass::pushUntexturedBatch: params.mVertexBuffer is nullptr. drawRange skipped." << LL_ENDL;
        return;
    }
    // </Vulkanstorm>

    applyModelMatrix(params);

    params.mVertexBuffer->setBuffer();
    drawSurface(params);
}

// static
bool LLRenderPass::uploadMatrixPalette(LLDrawInfo& params)
{
    // upload matrix palette to shader
    return uploadMatrixPalette(params.mAvatar, params.mSkinInfo);
}

namespace
{
inline void bind_skin_palette_to_shader(const LLVOAvatar::MatrixPaletteCache& mpc, U32 count)
{
    LLGLSLShader* shader = LLGLSLShader::sCurBoundShaderPtr;
    if (auto* active=llshadowreuse::Draw::current)
    {
        active->palette=&mpc;
        active->shader=shader;
    }
    const S32 offset = LLSkinPaletteSSBO::upload(mpc, count);
    if (offset >= 0)
    {
        shader->uniform1i(LLShaderMgr::SKIN_PALETTE_OFFSET, offset);
    }
    else
    {
        shader->uniform1i(LLShaderMgr::SKIN_PALETTE_OFFSET, -1);
        shader->uniformMatrix3x4fv(LLViewerShaderMgr::AVATAR_MATRIX,
            count,
            false,
            (GLfloat*)&(mpc.mGLMp[0]));
    }
}
}

//static
bool LLRenderPass::uploadMatrixPalette(LLVOAvatar* avatar, const LLMeshSkinInfo* skinInfo) // <FS:Beq/> be defensive about UAF with skinInfo during LocalMesh
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_AVATAR;

    if (!avatar)
    {
        return false;
    }
    const LLVOAvatar::MatrixPaletteCache& mpc = avatar->updateSkinInfoMatrixPalette(skinInfo);
    U32 count = static_cast<U32>(mpc.mMatrixPalette.size());

    if (count == 0)
    {
        //skin info not loaded yet, don't render
        return false;
    }

    bind_skin_palette_to_shader(mpc, count);

    return true;
}

// Returns true if rendering should proceed
//static
bool LLRenderPass::uploadMatrixPalette(LLVOAvatar* avatar, const LLMeshSkinInfo* skinInfo, const LLVOAvatar*& lastAvatar, U64& lastMeshId, bool& skipLastSkin)// <FS:Beq/> be defensive about UAF with skinInfo during LocalMesh
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_AVATAR;

    llassert(skinInfo);
    llassert(LLGLSLShader::sCurBoundShaderPtr);

    if (!avatar)
    {
        return false;
    }

    if (avatar == lastAvatar && skinInfo->mHash == lastMeshId)
    {
        return !skipLastSkin;
    }

    const LLVOAvatar::MatrixPaletteCache& mpc = avatar->updateSkinInfoMatrixPalette(skinInfo);
    U32 count = static_cast<U32>(mpc.mMatrixPalette.size());
    // skipLastSkin -> skin info not loaded yet, don't render
    skipLastSkin = !bool(count);
    lastAvatar = avatar;
    lastMeshId = skinInfo->mHash;

    if (!skipLastSkin)
    {
        bind_skin_palette_to_shader(mpc, count);
    }

    return !skipLastSkin;
}

// Returns true if rendering should proceed
//static
bool LLRenderPass::uploadMatrixPalette(LLVOAvatar* avatar, const LLMeshSkinInfo* skinInfo, const LLVOAvatar*& lastAvatar, U64& lastMeshId, const LLGLSLShader*& lastAvatarShader, bool& skipLastSkin)// <FS:Beq/> be defensive about UAF with skinInfo during LocalMesh
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_AVATAR;

    llassert(skinInfo);
    llassert(LLGLSLShader::sCurBoundShaderPtr);

    if (!avatar)
    {
        return false;
    }

    if (avatar == lastAvatar && skinInfo->mHash == lastMeshId && lastAvatarShader == LLGLSLShader::sCurBoundShaderPtr)
    {
        return !skipLastSkin;
    }

    const LLVOAvatar::MatrixPaletteCache& mpc = avatar->updateSkinInfoMatrixPalette(skinInfo);
    U32 count = static_cast<U32>(mpc.mMatrixPalette.size());
    // skipLastSkin -> skin info not loaded yet, don't render
    skipLastSkin = !bool(count);
    lastAvatar = avatar;
    lastMeshId = skinInfo->mHash;
    lastAvatarShader = LLGLSLShader::sCurBoundShaderPtr;

    if (!skipLastSkin)
    {
        bind_skin_palette_to_shader(mpc, count);
    }

    return !skipLastSkin;
}

void setup_texture_matrix(LLDrawInfo& params)
{
    if (params.mTextureMatrix)
    { //special case implementation of texture animation here because of special handling of textures for PBR batches
        gGL.getTexUnit(0)->activate();
        gGL.matrixMode(LLRender::MM_TEXTURE);
        gGL.loadMatrix((GLfloat*)params.mTextureMatrix->mMatrix);
        gPipeline.mTextureMatrixOps++;
    }
}

void teardown_texture_matrix(LLDrawInfo& params)
{
    if (params.mTextureMatrix)
    {
        gGL.matrixMode(LLRender::MM_TEXTURE0);
        gGL.loadIdentity();
        gGL.matrixMode(LLRender::MM_MODELVIEW);
    }
}

void LLRenderPass::pushGLTFBatches(U32 type, bool textured)
{
    if (textured)
    {
        pushGLTFBatches(type);
    }
    else
    {
        pushUntexturedGLTFBatches(type);
    }
}

void LLRenderPass::pushGLTFBatches(U32 type)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_DRAWPOOL("pushGLTFBatch");
        LLDrawInfo& params = **i;
        LLCullResult::increment_iterator(i, end);

        pushGLTFBatch(params);
    }
}

void LLRenderPass::pushUntexturedGLTFBatches(U32 type)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_DRAWPOOL("pushGLTFBatch");
        LLDrawInfo& params = **i;
        LLCullResult::increment_iterator(i, end);

        pushUntexturedGLTFBatch(params);
    }
}

// static
void LLRenderPass::pushGLTFBatch(LLDrawInfo& params)
{
    auto& mat = params.mGLTFMaterial;

    if (mat.notNull())
    {
        mat->bind(params.mTexture);
    }

    LLGLDisable cull_face(mat.notNull() && mat->mDoubleSided ? GL_CULL_FACE : 0);

    setup_texture_matrix(params);

    applyModelMatrix(params);

    drawTexturedSurface(params,render_extract::m5::Surface::pbr);

    teardown_texture_matrix(params);
}

// static
void LLRenderPass::pushUntexturedGLTFBatch(LLDrawInfo& params)
{
    auto& mat = params.mGLTFMaterial;

    // <Vulkanstorm> the null-buffer guard pushBatch has
    if (params.mVertexBuffer == nullptr)
    {
        LL_WARNS_ONCE() << "LLRenderPass::pushUntexturedGLTFBatch: params.mVertexBuffer is nullptr. drawRange skipped." << LL_ENDL;
        return;
    }
    // </Vulkanstorm>

    LLGLDisable cull_face(mat.notNull() && mat->mDoubleSided ? GL_CULL_FACE : 0); // <Vulkanstorm/> material null check

    applyModelMatrix(params);

    params.mVertexBuffer->setBuffer();
    drawSurface(params);
}

void LLRenderPass::pushRiggedGLTFBatches(U32 type, bool textured)
{
    if (textured)
    {
        pushRiggedGLTFBatches(type);
    }
    else
    {
        pushUntexturedRiggedGLTFBatches(type);
    }
}

void LLRenderPass::pushRiggedGLTFBatches(U32 type)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    const LLVOAvatar* lastAvatar = nullptr;
    U64 lastMeshId = 0;
    bool skipLastSkin = false;

    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_DRAWPOOL("pushRiggedGLTFBatch");
        LLDrawInfo& params = **i;
        LLCullResult::increment_iterator(i, end);

        pushRiggedGLTFBatch(params, lastAvatar, lastMeshId, skipLastSkin);
    }
}

void LLRenderPass::pushUntexturedRiggedGLTFBatches(U32 type)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    const LLVOAvatar* lastAvatar = nullptr;
    U64 lastMeshId = 0;
    bool skipLastSkin = false;

    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_DRAWPOOL("pushRiggedGLTFBatch");
        LLDrawInfo& params = **i;
        LLCullResult::increment_iterator(i, end);

        pushUntexturedRiggedGLTFBatch(params, lastAvatar, lastMeshId, skipLastSkin);
    }
}


// static
void LLRenderPass::pushRiggedGLTFBatch(LLDrawInfo& params, const LLVOAvatar*& lastAvatar, U64& lastMeshId, bool& skipLastSkin)
{
    if (uploadMatrixPalette(params.mAvatar, params.mSkinInfo, lastAvatar, lastMeshId, skipLastSkin))
    {
        pushGLTFBatch(params);
    }
}

// static
void LLRenderPass::pushUntexturedRiggedGLTFBatch(LLDrawInfo& params, const LLVOAvatar*& lastAvatar, U64& lastMeshId, bool& skipLastSkin)
{
    if (uploadMatrixPalette(params.mAvatar, params.mSkinInfo, lastAvatar, lastMeshId, skipLastSkin))
    {
        pushUntexturedGLTFBatch(params);
    }
}
