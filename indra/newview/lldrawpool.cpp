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
#include "llgeometrydraw.h"
#include "llsurfacebindings.h"
#include "llmeshdraw.h"
#include "llenvironment.h"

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

// Only the two deferred diffuse programs can submit adjacent texture
// ranges here. All other users of pushBatch retain one draw per call.
static U32 pushTexturedRange(LLDrawInfo& params, bool texture, bool batch_textures,
                             LLCullResult::drawinfo_iterator first, LLCullResult::drawinfo_iterator end);

void LLRenderPass::pushBatches(U32 type, bool texture, bool batch_textures)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    if (texture)
    {
        auto* begin = gPipeline.beginRenderMap(type);
        auto* end = gPipeline.endRenderMap(type);
        LLGLSLShader* cur = LLGLSLShader::sCurBoundShaderPtr;
        const bool isOcclusion = (cur == &gOcclusionProgram);
        const bool isShiny = (type == PASS_FULLBRIGHT_SHINY || type == PASS_SHINY);
        for (LLCullResult::drawinfo_iterator i = begin; i != end; )
        {
            if (cur)
            {
                const U32 meshCount = isOcclusion
                    ? llmeshdraw::submitUntexturedRange(i, end, *cur, false, false)
                    : llmeshdraw::submitSimpleOrMaskRange(i, end, *cur, false, batch_textures, false, isShiny, false);
                if (meshCount > 0)
                {
                    i += meshCount - 1;
                    LLCullResult::increment_iterator(i, end);
                    continue;
                }
            }
            const bool adjacent = batch_textures && type == PASS_SIMPLE;
            const U32 count = pushTexturedRange(**i, texture, batch_textures, adjacent ? i : nullptr, end);
            i += count - 1;
            LLCullResult::increment_iterator(i, end);
        }
    }
    else
    {
        pushUntexturedBatches(type);
    }
}

void LLRenderPass::pushUntexturedBatches(U32 type)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    LLGLSLShader* cur = LLGLSLShader::sCurBoundShaderPtr;
    const bool use_device = llgeometry::active();
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        if (cur)
        {
            const U32 meshCount = llmeshdraw::submitUntexturedRange(i, end, *cur, false, false);
            if (meshCount > 0)
            {
                i += meshCount - 1;
                LLCullResult::increment_iterator(i, end);
                continue;
            }
        }
        LLDrawInfo* pparams = *i;
        if (use_device && pparams->mCount && pparams->mVertexBuffer &&
            !pparams->mAvatar && !pparams->mSkinInfo)
        {
            applyModelMatrix(*pparams);
            // This pass changes only the model matrix between plain draws.
            const U32 consumed = llgeometry::drawAdjacent(i, end,
                [](const LLDrawInfo&, const LLDrawInfo&) { return true; });
            i += consumed - 1;
        }
        else
        {
            pushUntexturedBatch(*pparams);
        }
        LLCullResult::increment_iterator(i, end);
    }
}

void LLRenderPass::pushSunBatches(const U32* types, U32 pass_count)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    if (LLGLSLShader::sCurBoundShaderPtr &&
        llmeshdraw::submitSunSolidBatches(types, pass_count, *LLGLSLShader::sCurBoundShaderPtr))
    {
        return;
    }
    // All these opaque passes use one shadow shader and no textures.
    // Join adjacent publications even across material lists. Collect only
    // references to complete draws from this cull, never copies of vertices.
    constexpr U32 limit = 64;
    LLDrawInfo* draws[limit];
    U32 used = 0;
    auto flush = [&]()
    {
        auto* const end = draws + used;
        for (auto* it = draws; it != end; )
        {
            applyModelMatrix(**it);
            it += llgeometry::drawAdjacent(it, end,
                [](const LLDrawInfo&, const LLDrawInfo&) { return true; });
        }
        used = 0;
    };

    for (U32 pass = 0; pass < pass_count; ++pass)
    {
        auto* const end = gPipeline.endRenderMap(types[pass]);
        for (auto* it = gPipeline.beginRenderMap(types[pass]); it != end; ++it)
        {
            auto* item = *it;
            if (!item || !item->mCount || !item->mVertexBuffer) continue;
            if (item->mAvatar || item->mSkinInfo)
            {
                flush();
                pushUntexturedBatch(*item);
                continue;
            }
            draws[used++] = item;
            if (used == limit) flush();
        }
    }
    flush();
}

void LLRenderPass::pushRiggedBatches(U32 type, bool texture, bool batch_textures)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;

    if (texture)
    {
        const LLVOAvatar* lastAvatar = nullptr;
        U64 lastMeshId = 0;
        bool skipLastSkin = false;
        LLGLSLShader* cur = LLGLSLShader::sCurBoundShaderPtr;
        const bool isShiny = (type == PASS_FULLBRIGHT_SHINY_RIGGED);
        auto* begin = gPipeline.beginRenderMap(type);
        auto* end = gPipeline.endRenderMap(type);
        for (LLCullResult::drawinfo_iterator i = begin; i != end; )
        {
            if (cur)
            {
                const U32 meshCount = llmeshdraw::submitSimpleOrMaskRange(i, end, *cur, true, batch_textures, false, isShiny, false);
                if (meshCount > 0)
                {
                    i += meshCount - 1;
                    LLCullResult::increment_iterator(i, end);
                    lastAvatar = nullptr;
                    continue;
                }
            }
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
    LLGLSLShader* cur = LLGLSLShader::sCurBoundShaderPtr;
    const bool use_device = llgeometry::active();
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        if (cur)
        {
            const U32 meshCount = llmeshdraw::submitUntexturedRange(i, end, *cur, true, false);
            if (meshCount > 0)
            {
                i += meshCount - 1;
                LLCullResult::increment_iterator(i, end);
                lastAvatar = nullptr;
                continue;
            }
        }
        LLDrawInfo& params = **i;
        if (params.mSkinInfo &&
            uploadMatrixPalette(params.mAvatar, params.mSkinInfo, lastAvatar, lastMeshId, skipLastSkin))
        {
            if (use_device && params.mVertexBuffer && params.mCount && i + 1 != end)
            {
                // Finish this run while the exact owner and skin are bound.
                applyModelMatrix(params);
                i += llgeometry::drawAdjacent<64, true>(i, end,
                    [](const LLDrawInfo&, const LLDrawInfo&) { return true; }) - 1;
            }
            else
            {
                pushUntexturedBatch(params);
            }
        }
        LLCullResult::increment_iterator(i, end);
    }
}

void LLRenderPass::pushMaskBatches(U32 type, bool texture, bool batch_textures)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    LLGLSLShader* cur = LLGLSLShader::sCurBoundShaderPtr;
    const bool isShadow = LLPipeline::sShadowRender;
    const S32 sunUp = isShadow ? (LLEnvironment::instance().getIsSunUp() ? 1 : 0) : 0;
    const F32 shadowW = isShadow ? static_cast<F32>(LLRenderTarget::sCurResX) : 0.f;
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        if (cur)
        {
            const U32 meshCount = llmeshdraw::submitSimpleOrMaskRange(
                i, end, *cur, false, batch_textures, true, false, isShadow, sunUp, shadowW, 0.f);
            if (meshCount > 0)
            {
                i += meshCount - 1;
                LLCullResult::increment_iterator(i, end);
                continue;
            }
        }
        LLGLSLShader::sCurBoundShaderPtr->setMinimumAlpha((*i)->mAlphaMaskCutoff);
        const bool adjacent = batch_textures && type == PASS_ALPHA_MASK;
        const U32 count = pushTexturedRange(**i, texture, batch_textures, adjacent ? i : nullptr, end);
        i += count - 1;
        LLCullResult::increment_iterator(i, end);
    }
}

void LLRenderPass::pushRiggedMaskBatches(U32 type, bool texture, bool batch_textures)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    const LLVOAvatar* lastAvatar = nullptr;
    U64 lastMeshId = 0;
    bool skipLastSkin = false;
    LLGLSLShader* cur = LLGLSLShader::sCurBoundShaderPtr;
    const bool isShadow = LLPipeline::sShadowRender;
    const S32 sunUp = isShadow ? (LLEnvironment::instance().getIsSunUp() ? 1 : 0) : 0;
    const F32 shadowW = isShadow ? static_cast<F32>(LLRenderTarget::sCurResX) : 0.f;
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        if (cur)
        {
            const U32 meshCount = llmeshdraw::submitSimpleOrMaskRange(
                i, end, *cur, true, batch_textures, true, false, isShadow, sunUp, shadowW, 0.f);
            if (meshCount > 0)
            {
                i += meshCount - 1;
                LLCullResult::increment_iterator(i, end);
                lastAvatar = nullptr;
                continue;
            }
        }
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

static bool sameDiffuseInputs(const LLDrawInfo& a, const LLDrawInfo& b)
{
    // Match the exact units selected by bindFast below. A missing image
    // needs per-draw recovery and cannot share the first draw's bindings.
    if (b.mTextureMatrix || b.mMaterial || b.mGLTFMaterial || a.mAlphaMaskCutoff != b.mAlphaMaskCutoff)
    {
        return false;
    }
    const auto size = a.mTextureList.size();
    if (size != b.mTextureList.size())
    {
        return false;
    }
    if (size <= 1)
    {
        return a.mTexture && a.mTexture == b.mTexture && a.mTexture->getTexName();
    }
    for (size_t unit = 0; unit < size; ++unit)
    {
        const auto& image = a.mTextureList[unit];
        if (!image || image != b.mTextureList[unit] || !image->getTexName())
        {
            return false;
        }
    }
    return true;
}

static U32 pushTexturedRange(LLDrawInfo& params, bool texture, bool batch_textures,
                             LLCullResult::drawinfo_iterator first, LLCullResult::drawinfo_iterator end)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    llassert(texture);

    if (!params.mCount)
    {
        return 1;
    }

    LLRenderPass::applyModelMatrix(params);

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
        return 1;
    }
    // </FS:Beq>
    const bool device = llgeometry::inGBuffer();
    if (first && first + 1 != end && device && params.mVertexBuffer->volume() &&
        !params.mTextureMatrix && !params.mAvatar && !params.mSkinInfo &&
        !params.mMaterial && !params.mGLTFMaterial)
    {
        return llgeometry::drawAdjacent(first, end, sameDiffuseInputs);
    }
    llgeometry::drawIndexed(params, device);
    if (tex_setup)
    {
        gGL.matrixMode(LLRender::MM_TEXTURE0);
        gGL.loadIdentity();
        gGL.matrixMode(LLRender::MM_MODELVIEW);
    }
    return 1;
}

void LLRenderPass::pushBatch(LLDrawInfo& params, bool texture, bool batch_textures)
{
    pushTexturedRange(params, texture, batch_textures, nullptr, nullptr);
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
    params.mVertexBuffer->drawRange(LLRender::TRIANGLES, params.mStart, params.mEnd, params.mCount, params.mOffset);
}

// static
bool LLRenderPass::uploadMatrixPalette(LLDrawInfo& params)
{
    // upload matrix palette to shader
    return uploadMatrixPalette(params.mAvatar, params.mSkinInfo);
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

    LLGLSLShader::sCurBoundShaderPtr->uniformMatrix3x4fv(LLViewerShaderMgr::AVATAR_MATRIX,
        count,
        false,
        (GLfloat*)&(mpc.mGLMp[0]));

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
        LLGLSLShader::sCurBoundShaderPtr->uniformMatrix3x4fv(LLViewerShaderMgr::AVATAR_MATRIX,
            count,
            false,
            (GLfloat*)&(mpc.mGLMp[0]));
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
        LLGLSLShader::sCurBoundShaderPtr->uniformMatrix3x4fv(LLViewerShaderMgr::AVATAR_MATRIX,
            count,
            false,
            (GLfloat*)&(mpc.mGLMp[0]));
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

// Only the primary G-buffer lists own a sequence of material bindings.
// Preview, glow, impostor and shadow callers retain their own cutoff rules.
static bool ownsWorldSurfaces()
{
    return llgeometry::inGBuffer() && !LLPipeline::sShadowRender && !LLPipeline::sImpostorRender &&
        !LLPipeline::sRenderingHUDs && !LLPipeline::sReflectionRender;
}

// Only borrow the bindings produced by this very draw. A missing GL name
// can be replaced during bind, so it must have its own recovery opportunity.
static bool pbrImagesReady(const LLFetchedGLTFMaterial& material, const LLGLSLShader& shader)
{
    const auto bound = [&](S32 role, LLViewerTexture* texture)
    {
        if (role < 0 || U32(role) >= shader.mTexture.size()) return false;
        const S32 channel = shader.getTextureChannel(role);
        if (channel < 0) return role == LLShaderMgr::EMISSIVE_MAP;
        if (U32(channel) >= LL_NUM_TEXTURE_LAYERS || !texture || !texture->getTexName()) return false;
        auto* slot = gGL.getTexUnit(channel);
        return slot->getCurrType() == LLTexUnit::TT_TEXTURE && slot->getCurrTexture() == texture->getTexName();
    };
    auto* white = LLViewerFetchedTexture::sWhiteImagep.get();
    auto* normal = material.mNormalTexture.get();
    return bound(LLShaderMgr::DIFFUSE_MAP, material.mBaseColorTexture ? material.mBaseColorTexture.get() : white) &&
        bound(LLShaderMgr::BUMP_MAP, normal && normal->getDiscardLevel() <= 4 ?
              normal : LLViewerFetchedTexture::sFlatNormalImagep.get()) &&
        bound(LLShaderMgr::SPECULAR_MAP, material.mMetallicRoughnessTexture ?
              material.mMetallicRoughnessTexture.get() : white) &&
        bound(LLShaderMgr::EMISSIVE_MAP, material.mEmissiveTexture ? material.mEmissiveTexture.get() : white);
}

static bool samePbrInputs(const LLDrawInfo& a, const LLDrawInfo& b)
{
    // One fetched object fixes the factors, UV transforms and sidedness.
    // Media and animated UVs always keep their individual binding calls.
    return a.mGLTFMaterial == b.mGLTFMaterial && !b.mTexture && !b.mTextureMatrix;
}

static U32 drawGLTFBatch(LLDrawInfo& params, llsurface::Bindings* surfaces,
                         LLCullResult::drawinfo_iterator first = nullptr,
                         LLCullResult::drawinfo_iterator end = nullptr)
{
    auto& mat = params.mGLTFMaterial;
    if (mat.notNull())
    {
        if (surfaces)
        {
            surfaces->pbr(*LLGLSLShader::sCurBoundShaderPtr, *mat, params.mTexture);
        }
        else
        {
            mat->bind(params.mTexture);
        }
    }

    LLGLDisable cull_face(mat.notNull() && mat->mDoubleSided ? GL_CULL_FACE : 0);
    setup_texture_matrix(params);
    LLRenderPass::applyModelMatrix(params);
    if (surfaces && first && first + 1 != end && first[1] && mat && !params.mTexture && !params.mTextureMatrix &&
        params.mVertexBuffer && params.mVertexBuffer->volume() && samePbrInputs(params, **(first + 1)) &&
        pbrImagesReady(*mat, *LLGLSLShader::sCurBoundShaderPtr))
    {
        return llgeometry::drawAdjacent<64, true>(first, end, samePbrInputs);
    }
    llgeometry::drawIndexed(params, llgeometry::inGBuffer());
    teardown_texture_matrix(params);
    return 1;
}

void LLRenderPass::pushGLTFBatches(U32 type)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    llsurface::Bindings surfaces;
    auto* bindings = ownsWorldSurfaces() ? &surfaces : nullptr;
    LLGLSLShader* cur = LLGLSLShader::sCurBoundShaderPtr;
    const bool isGlow = (type == PASS_GLTF_GLOW);
    const bool isShadow = LLPipeline::sShadowRender;
    const S32 sunUp = isShadow ? (LLEnvironment::instance().getIsSunUp() ? 1 : 0) : 0;
    const F32 shadowW = isShadow ? static_cast<F32>(LLRenderTarget::sCurResX) : 0.f;
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_DRAWPOOL("pushGLTFBatch");
        if (cur)
        {
            const U32 meshCount = llmeshdraw::submitPbrRange(i, end, *cur, false, isGlow, isShadow, sunUp, shadowW);
            if (meshCount > 0)
            {
                i += meshCount - 1;
                LLCullResult::increment_iterator(i, end);
                surfaces.invalidate();
                continue;
            }
        }
        LLDrawInfo& params = **i;
        i += drawGLTFBatch(params, bindings, i, end) - 1;
        LLCullResult::increment_iterator(i, end);
    }
}

void LLRenderPass::pushUntexturedGLTFBatches(U32 type)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    LLGLSLShader* cur = LLGLSLShader::sCurBoundShaderPtr;
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_DRAWPOOL("pushGLTFBatch");
        if (cur)
        {
            const U32 meshCount = llmeshdraw::submitUntexturedRange(i, end, *cur, false, true);
            if (meshCount > 0)
            {
                i += meshCount - 1;
                LLCullResult::increment_iterator(i, end);
                continue;
            }
        }
        LLDrawInfo& params = **i;
        LLCullResult::increment_iterator(i, end);

        pushUntexturedGLTFBatch(params);
    }
}

// static
void LLRenderPass::pushGLTFBatch(LLDrawInfo& params)
{
    drawGLTFBatch(params, nullptr);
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
    params.mVertexBuffer->drawRange(LLRender::TRIANGLES, params.mStart, params.mEnd, params.mCount, params.mOffset);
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
    llsurface::Bindings surfaces;
    const bool own_surfaces = ownsWorldSurfaces();
    const LLVOAvatar* lastAvatar = nullptr;
    U64 lastMeshId = 0;
    bool skipLastSkin = false;
    LLGLSLShader* cur = LLGLSLShader::sCurBoundShaderPtr;
    const bool isGlow = (type == PASS_GLTF_GLOW_RIGGED);
    const bool isShadow = LLPipeline::sShadowRender;
    const S32 sunUp = isShadow ? (LLEnvironment::instance().getIsSunUp() ? 1 : 0) : 0;
    const F32 shadowW = isShadow ? static_cast<F32>(LLRenderTarget::sCurResX) : 0.f;

    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_DRAWPOOL("pushRiggedGLTFBatch");
        if (cur)
        {
            const U32 meshCount = llmeshdraw::submitPbrRange(i, end, *cur, true, isGlow, isShadow, sunUp, shadowW);
            if (meshCount > 0)
            {
                i += meshCount - 1;
                LLCullResult::increment_iterator(i, end);
                surfaces.invalidate();
                lastAvatar = nullptr;
                continue;
            }
        }
        LLDrawInfo& params = **i;

        if (own_surfaces)
        {
            if (surfaces.skin(*LLGLSLShader::sCurBoundShaderPtr, params.mAvatar, params.mSkinInfo))
            {
                i += drawGLTFBatch(params, &surfaces, i, end) - 1;
            }
        }
        else
        {
            pushRiggedGLTFBatch(params, lastAvatar, lastMeshId, skipLastSkin);
        }
        LLCullResult::increment_iterator(i, end);
    }
}

void LLRenderPass::pushUntexturedRiggedGLTFBatches(U32 type)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    const LLVOAvatar* lastAvatar = nullptr;
    U64 lastMeshId = 0;
    bool skipLastSkin = false;
    LLGLSLShader* cur = LLGLSLShader::sCurBoundShaderPtr;

    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_DRAWPOOL("pushRiggedGLTFBatch");
        if (cur)
        {
            const U32 meshCount = llmeshdraw::submitUntexturedRange(i, end, *cur, true, true);
            if (meshCount > 0)
            {
                i += meshCount - 1;
                LLCullResult::increment_iterator(i, end);
                lastAvatar = nullptr;
                continue;
            }
        }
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
