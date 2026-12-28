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
};

// An alpha layer can hide an area of a system body part, such as the feet
// under a pair of shoes. shown(uv) tells whether the skin is there. A
// triangle goes when none of seven places on it is shown.
template<class Shown,class UV>
bool hiddenTriangle(const Shown& shown,const UV& a,const UV& b,const UV& c)
{
    return !shown(a) && !shown(b) && !shown(c) && !shown((a+b)*.5f) && !shown((b+c)*.5f) &&
        !shown((c+a)*.5f) && !shown((a+b+c)*(1.f/3.f));
}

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

// The lengths of a rigged mesh's three axes in the bind pose. m is the bind
// shape times the first joint's inverse bind matrix, row vectors. The inverse
// carries the units of the creator's tool, and one over the joint's scale: a
// collision volume's is far from 1, and would make an earring outrank a body.
inline std::array<float,3> bindAxes(const float* m,const float* jointScale)
{
    std::array<float,3> axes;
    for (int k=0;k<3;++k)
        axes[k]=std::hypot(m[4*k]*jointScale[0],m[4*k+1]*jointScale[1],m[4*k+2]*jointScale[2]);
    return axes;
}

// How large a worn mesh is in the bind pose, from its box and its axes. The
// pose does not change it.
inline float wornSize(const std::array<float,3>& box,const std::array<float,3>& axes)
{
    const float x=box[0]*axes[0], y=box[1]*axes[1], z=box[2]*axes[2];
    const float size=x*y+y*z+z*x;
    return size>0.f && size<1.e12f ? size : 0.f;
}

// The next frame on which a wearer's pieces are listed again: every
// planFrames, on a frame of its own, so a crowd's lists are spread out.
constexpr unsigned planFrames=32;
inline unsigned nextPlan(unsigned frame,unsigned wearer)
{
    return frame+planFrames-(frame+wearer)%planFrames;
}

// Largest first, equal sizes in the order of attachment.
template<class Piece>
void largestFirst(std::vector<Piece>& pieces)
{
    std::sort(pieces.begin(),pieces.end(),[](const Piece& a,const Piece& b) {
        return a.size!=b.size ? a.size>b.size : a.order<b.order;
    });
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
