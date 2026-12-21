// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Read the same mesh groups updateMeshVisibility() hides, independent
// of camera LOD, the proxy cache and whether the replacement is ready.
namespace llproxy
{
struct BodyVisibility
{
    using Mesh=LLAvatarAppearanceDefines::EMeshIndex;
    using Bake=LLAvatarAppearanceDefines::ETextureIndex;
    unsigned visible=0, transparent=0, unverified=0;

    static constexpr unsigned bit(Mesh id) { return 1u<<id; }
    bool has(Mesh id) const { return (visible&bit(id))!=0; }

    template<class Avatar>
    static BodyVisibility read(Avatar& avatar)
    {
        using namespace LLAvatarAppearanceDefines;
        BodyVisibility body;
        if (!avatar.isBuilt() || !avatar.mTEImages) return body;
        const auto add=[&](Mesh id,Bake baked) {
            const auto* group=avatar.getMeshLODGroup(id);
            if (!group || !group->isMeshVisible() || avatar.getNumTEs()<=baked ||
                !avatar.getTEImage(U8(baked)) || !avatar.isTextureVisible(baked)) return;
            // A bake can have a normal UUID yet contain no visible texels.
            // Inspect the selected joint's actual binding, including hair's
            // unbaked fallback. An unavailable LOD or unknown image retains
            // the old eligibility until its replacement has been published.
            bool known=false;
            for (auto* mesh:group->mMeshParts)
            {
                if (!mesh || !mesh->getValid()) continue;
                if (mesh->getMeshID()!=int(id)) break;
                if (!mesh->isMeshVisible()) return;
                if (!avatar.mIsDummy && mesh->hasFullyTransparentTexture())
                {
                    body.transparent|=bit(id);
                    return;
                }
                known=!avatar.mIsDummy && mesh->hasKnownAlphaCoverage();
                break;
            }
            if (!known) body.unverified|=bit(id);
            body.visible|=bit(id);
        };
        add(MESH_ID_HEAD,TEX_HEAD_BAKED);
        add(MESH_ID_EYELASH,TEX_HEAD_BAKED);
        add(MESH_ID_HAIR,TEX_HAIR_BAKED);
        add(MESH_ID_EYEBALL_LEFT,TEX_EYES_BAKED);
        add(MESH_ID_EYEBALL_RIGHT,TEX_EYES_BAKED);
        add(MESH_ID_UPPER_BODY,TEX_UPPER_BAKED);
        add(MESH_ID_LOWER_BODY,TEX_LOWER_BAKED);
        if (avatar.isWearingWearableType(LLWearableType::WT_SKIRT)) add(MESH_ID_SKIRT,TEX_SKIRT_BAKED);
        return body;
    }

    llcomposite::person::Sections sections() const
    {
        using namespace LLAvatarAppearanceDefines;
        return {has(MESH_ID_HEAD),has(MESH_ID_UPPER_BODY),has(MESH_ID_LOWER_BODY)};
    }
    unsigned anatomy() const
    {
        using namespace LLAvatarAppearanceDefines;
        return visible & (bit(MESH_ID_HEAD)|bit(MESH_ID_UPPER_BODY)|bit(MESH_ID_LOWER_BODY));
    }
    bool whole() const
    {
        const auto parts=sections();
        return parts.head && parts.upper && parts.lower;
    }
};

// Return the minimum sampled alpha. Zero means the material ignores alpha,
// values above one mean even a white texture fails. Use the same lower
// bound as the Stochastic blend caster in pipeline.cpp.
template<class Entry>
float wornRule(const Entry& te,bool blended,bool masked=false)
{
    constexpr float blendFloor=.05f;
    if (!te.isGLTFRenderMaterialReady()) return 0.f;
    float factor=te.getColor().mV[3];
    float threshold=masked ? .598f : blended ? blendFloor : 0.f;
    if (const auto* mat=te.getGLTFRenderMaterial())
    {
        if (mat->mAlphaMode==LLGLTFMaterial::ALPHA_MODE_OPAQUE) return 0.f;
        factor=mat->mBaseColor.mV[3];
        threshold=mat->mAlphaMode==LLGLTFMaterial::ALPHA_MODE_MASK ? mat->mAlphaCutoff : blendFloor;
    }
    else if (const auto legacy=te.getMaterialParams())
    {
        const auto mode=legacy->getDiffuseAlphaMode();
        if (mode==LLMaterial::DIFFUSE_ALPHA_MODE_NONE || mode==LLMaterial::DIFFUSE_ALPHA_MODE_EMISSIVE)
            return 0.f;
        threshold=mode==LLMaterial::DIFFUSE_ALPHA_MODE_MASK ? legacy->getAlphaMaskCutoff()/255.f : blendFloor;
    }
    if (!(threshold>0.f && threshold<=1.f)) return 0.f;
    return factor>0.f ? threshold/factor : 2.f;
}

// Constant coverage only. In glTF, opaque materials ignore alpha, and
// a zero mask cutoff admits every texel. Unknown texture content stays
// eligible rather than suppressing a whole garment on a partial cutout.
template<class Entry>
bool faceVisible(const Entry& te)
{
    // A copied face may be waiting for its private override. Match the
    // shadow dirty feed and keep it eligible until the override resolves.
    if (!te.isGLTFRenderMaterialReady()) return true;
    if (const auto* mat=te.getGLTFRenderMaterial())
    {
        const bool mask=mat->mAlphaMode==LLGLTFMaterial::ALPHA_MODE_MASK;
        if (mat->mAlphaMode==LLGLTFMaterial::ALPHA_MODE_OPAQUE || (mask && mat->mAlphaCutoff==0.f))
            return true;
        const float alpha=mat->mBaseColor.mV[3];
        return alpha>0.f && (!mask || alpha>=mat->mAlphaCutoff) &&
            mat->mTextureId[LLGLTFMaterial::GLTF_TEXTURE_INFO_BASE_COLOR]!=IMG_INVISIBLE;
    }
    if (!(te.getColor().mV[3]>0.f)) return false;
    if (te.getID()!=IMG_INVISIBLE) return true;
    if (const auto legacy=te.getMaterialParams())
    {
        const auto mode=legacy->getDiffuseAlphaMode();
        return mode==LLMaterial::DIFFUSE_ALPHA_MODE_NONE || mode==LLMaterial::DIFFUSE_ALPHA_MODE_EMISSIVE ||
            (mode==LLMaterial::DIFFUSE_ALPHA_MODE_MASK && legacy->getAlphaMaskCutoff()==0);
    }
    return false;
}
}
