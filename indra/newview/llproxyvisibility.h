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
    unsigned visible=0;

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
            for (auto* mesh:group->mMeshParts)
            {
                if (!mesh || !mesh->getValid()) continue;
                if (mesh->getMeshID()!=int(id)) break;
                if (!mesh->isMeshVisible()) return;
                if (!avatar.mIsDummy && mesh->hasFullyTransparentTexture())
                    return;
                break;
            }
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

    person::Sections sections() const
    {
        using namespace LLAvatarAppearanceDefines;
        return {has(MESH_ID_HEAD),has(MESH_ID_UPPER_BODY),has(MESH_ID_LOWER_BODY)};
    }
    bool whole() const
    {
        const auto parts=sections();
        return parts.head && parts.upper && parts.lower;
    }
    void addPerson()
    {
        using namespace LLAvatarAppearanceDefines;
        visible|=bit(MESH_ID_HEAD)|bit(MESH_ID_UPPER_BODY)|bit(MESH_ID_LOWER_BODY);
    }
};

// The attachment point enumerates the root for the current wearer.
// Child prim state can be zero. Confirm membership in this very linkset
// so a detach or reparent cannot make two wearers submit the same mesh.
template<class Object>
bool wornLampPart(const Object* object,const Object* attachment)
{
    return object && attachment && !object->isDead() && !attachment->isDead() &&
        object->getRootEdit()==attachment && attachment->isAttachment() &&
        !attachment->isHUDAttachment() && !attachment->isAnimatedObject() &&
        !object->isHUDAttachment() && !object->isAnimatedObject();
}

template<class Avatar>
bool wearsRiggedMesh(const Avatar& avatar)
{
    for (const auto& entry:avatar.mAttachmentPoints)
    {
        const auto* point=entry.second;
        if (!point || point->getIsHUDAttachment()) continue;
        for (const auto& root:point->mAttachedObjects)
        {
            if (!root || root->isDead() || root->isAnimatedObject()) continue; // a worn animesh is a caster of its own
            if (root->isRiggedMesh()) return true;
            for (const auto& child:root->getChildren())
                if (child && !child->isDead() && child->isRiggedMesh()) return true;
        }
    }
    return false;
}

// The sections another avatar casts. Its worn meshes are only coarse
// shells under a cap, so a mesh body that hides the system body leaves
// gaps in the shadow: the articulated person fills the hidden sections.
// A body hidden without any rigged mesh stays hidden.
template<class Avatar>
BodyVisibility crowdBody(const Avatar& avatar,BodyVisibility body)
{
    if (!body.whole() && wearsRiggedMesh(avatar)) body.addPerson();
    return body;
}

// Constant coverage only. In glTF, opaque materials ignore alpha, and
// a zero mask cutoff admits every texel. Unknown texture content stays
// eligible rather than suppressing a whole garment on a partial cutout.
template<class Entry>
bool faceVisible(const Entry& te)
{
    // a face whose material is not settled yet stays a caster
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
