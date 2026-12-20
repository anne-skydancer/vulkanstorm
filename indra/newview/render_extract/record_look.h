// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "record_look_data.h"
#include "../llvovolume.h"
#include "../llface.h"
#include "../llfetchedgltfmaterial.h"
#include "llmaterial.h"
#include "lltextureentry.h"
#include <algorithm>

namespace render_extract::records
{
namespace look_detail
{
inline LookID id(const LLUUID& uuid)
{
    LookID result;
    static_assert(sizeof(uuid.mData) == result.size());
    std::copy_n(uuid.mData,result.size(),result.begin());
    return result;
}

inline LookTexture texture(const LLViewerTexture* image)
{
    if (!image) return {};
    return id(image->getID());
}

inline LookLegacy legacy(const LLMaterial& source)
{
    LookLegacy m;
    m.normal = id(source.getNormalID());
    m.specular = id(source.getSpecularID());
    m.normalUV = {source.getNormalRepeatX(),source.getNormalRepeatY(),
                  source.getNormalOffsetX(),source.getNormalOffsetY(),source.getNormalRotation()};
    m.specularUV = {source.getSpecularRepeatX(),source.getSpecularRepeatY(),
                    source.getSpecularOffsetX(),source.getSpecularOffsetY(),source.getSpecularRotation()};
    std::copy_n(source.getSpecularLightColor().mV,4,m.specularColour.begin());
    m.exponent = source.getSpecularLightExponent();
    m.environment = source.getEnvironmentIntensity();
    m.alphaMode = source.getDiffuseAlphaMode();
    m.cutoff = source.getAlphaMaskCutoff();
    return m;
}

inline LookPbr pbr(const LLGLTFMaterial& source)
{
    LookPbr m;
    static_assert(LLGLTFMaterial::GLTF_TEXTURE_INFO_COUNT == 4);
    for (unsigned i=0; i<m.textures.size(); ++i)
    {
        const auto& transform = source.mTextureTransform[i];
        m.textures[i] = id(source.mTextureId[i]);
        m.transforms[i] = {transform.mScale.mV[0],transform.mScale.mV[1],
                           transform.mOffset.mV[0],transform.mOffset.mV[1],transform.mRotation};
    }
    std::copy_n(source.mBaseColor.mV,4,m.baseColour.begin());
    std::copy_n(source.mEmissiveColor.mV,3,m.emissive.begin());
    m.metallic = source.mMetallicFactor;
    m.roughness = source.mRoughnessFactor;
    m.cutoff = source.mAlphaCutoff;
    m.alphaMode = static_cast<std::uint8_t>(source.mAlphaMode);
    m.doubleSided = source.mDoubleSided;
    m.overrideDoubleSided = source.mOverrideDoubleSided;
    m.overrideAlphaMode = source.mOverrideAlphaMode;
    m.localTextureRevision = source.mLocalTexDataDigest;
    // The asset work queue parses a separate model. The main-loop callback
    // publishes the material. Overrides can be plain LLGLTFMaterial objects.
    if (const auto* fetched = dynamic_cast<const LLFetchedGLTFMaterial*>(&source))
    {
        m.fetchedType = true;
        m.fetching = fetched->isFetching();
        m.loaded = fetched->isLoaded();
        m.resolved = {texture(fetched->mBaseColorTexture.get()),texture(fetched->mNormalTexture.get()),
                      texture(fetched->mMetallicRoughnessTexture.get()),texture(fetched->mEmissiveTexture.get())};
    }
    return m;
}
}

// Main display thread only. Use the object overload for entries whose
// drawable has not arrived yet. Never force material resolution, request a
// texture, or inspect a worker's GL object from the record comparison.
inline Look look(const LLTextureEntry& te, const LLFace* face, const LLViewerObject* object, int index)
{
    Look result;
    result.diffuse = look_detail::id(te.getID());
    result.materialID = look_detail::id(te.getMaterialID().asUUID());
    result.uv = {te.getScaleS(),te.getScaleT(),te.getOffsetS(),te.getOffsetT(),te.getRotation()};
    std::copy_n(te.getColor().mV,4,result.colour.begin());
    result.glow = te.getGlow();
    result.shiny = te.getShiny();
    result.bump = te.getBumpmap();
    result.fullbright = te.getFullbright();
    result.texgen = static_cast<std::uint8_t>(te.getTexGen());
    result.mediaFlags = te.getMediaFlags();
    result.selected = te.isSelected();
    result.materialPending = te.hasPendingMaterialUpdate();
    if (const auto material = te.getMaterialParams()) result.material = look_detail::legacy(*material);
    const auto* base = te.getGLTFMaterial();
    if (base) result.base = look_detail::pbr(*base);
    if (const auto* overrides = te.getGLTFMaterialOverride()) result.overrides = look_detail::pbr(*overrides);
    // getGLTFRenderMaterial asserts on a nontrivial override with no
    // published render material. Preserve that pending state explicitly.
    result.renderReady = te.isGLTFRenderMaterialReady();
    if (result.renderReady)
    {
        const auto* render = te.getGLTFRenderMaterial();
        if (render == base) result.render = result.base;
        else if (render) result.render = look_detail::pbr(*render);
    }

    if (!object || object->isDead() || index < 0 || index >= object->getNumTEs()) return result;
    const auto slot = static_cast<U8>(index);
    if (object->getTE(slot) != &te) return result;
    result.hasObject = true;
    result.gltfID = look_detail::id(object->getRenderMaterialID(slot));
    // LLFace::getTexture() can swap diffuse bindings even through a const
    // reference. Read the object's published maps, including baked UUIDs.
    if (object->mTEImages) result.resolved[0] = look_detail::texture(object->mTEImages[slot].get());
    if (object->mTENormalMaps) result.resolved[1] = look_detail::texture(object->mTENormalMaps[slot].get());
    if (object->mTESpecularMaps) result.resolved[2] = look_detail::texture(object->mTESpecularMaps[slot].get());
    if (const auto* volume = dynamic_cast<const LLVOVolume*>(object))
    {
        result.animationSource = volume->mTextureAnimp != nullptr;
        result.animationMode = volume->mTexAnimMode;
    }

    if (!face || face->getViewerObject() != object || face->getTEOffset() != index) return result;
    result.hasFace = true;
    result.hasMedia = face->hasMedia();
    result.alphaPool = face->isInAlphaPool();
    result.faceFullbright = face->isState(LLFace::FULLBRIGHT);
    result.colourOverride = face->isState(LLFace::USE_FACE_COLOR);
    if (result.colourOverride) std::copy_n(face->getFaceColor().mV,4,result.faceColour.begin());
    result.animated = face->isState(LLFace::TEXTURE_ANIM);
    if (result.animated)
    {
        // The writer uses >= to suppress the bake. registerFace uses >
        // to select the per-draw matrix. Preserve the exact boundary.
        result.bakeThreshold = face->getVirtualSize() >= MIN_TEX_ANIM_SIZE;
        result.drawThreshold = face->getVirtualSize() > MIN_TEX_ANIM_SIZE;
    }
    if (face->mTextureMatrix)
    {
        auto& matrix = result.animation.emplace();
        for (unsigned i=0; i<4; ++i)
            std::copy_n(face->mTextureMatrix->mMatrix[i],4,matrix.begin()+4*i);
    }
    return result;
}

inline Look look(const LLTextureEntry& te, const LLFace* face)
{
    return look(te,face,face ? face->getViewerObject() : nullptr,face ? face->getTEOffset() : -1);
}
}
