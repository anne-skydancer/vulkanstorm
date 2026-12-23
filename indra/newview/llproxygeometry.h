// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llproxyshape.h"
#include "llcompositeperson.h"
#include "llcontrolavatar.h"
#include "llviewerjointattachment.h"
#include "llshadowownership.h"
#include "lltextureentry.h"
#include "llgltfmaterial.h"
#include "llproxyskin.h"
#include "llface.h"
#include "llvolume.h"
#include "llmaterial.h"
#include "llproxyvisibility.h"
#include "llproxyclassic.h"
#include "llproxyfit.h"
#include "llviewertexture.h"
#include "llimagegl.h"
#include "lldrawpool.h"

#include <bitset>
#include <map>
#include <tuple>
#include <utility>

namespace llproxy
{
// Display-thread owner. The cache retains neither posed vertices nor
// strong references to viewer objects. Dirty bones are read once per
// avatar, independently of visibility to the main camera.
class Geometry
{
    using Key=std::tuple<LLUUID,S32,S32,S32,S32,std::uintptr_t,std::uintptr_t>;
    struct Entry { Selection selection; U32 age; };
    std::map<Key,Entry> cache;
    Classic classic;
    Fitted fitted;
    bool own=false;
    U32 frame=0,work=0,patches=0,visited=0,builds=0;
    static constexpr U32 cacheLimit=16384, buildLimit=192, patchLimit=48;
    static constexpr U32 avatarLimit=128, visitLimit=80;
    bool full() const
    {
        return own ? visited>=1024 : visited>=visitLimit || patches>=patchLimit;
    }
    std::array<LLMatrix4a,LL_CHARACTER_MAX_ANIMATED_JOINTS> world;
    std::bitset<LL_CHARACTER_MAX_ANIMATED_JOINTS> haveWorld;
    std::array<LLMatrix4a,LL_MAX_JOINTS_PER_MESH_OBJECT> transforms;
    std::bitset<LL_MAX_JOINTS_PER_MESH_OBJECT> ready;
    pose::Matrix rigid{};

    // Unknown images, default material overrides and UV-less pieces keep
    // their previous solid coverage. Never sample a stale glTF binding.
    bool wornSurface(const LLFace& face,const LLTextureEntry& te,WornSurface& surface) const
    {
        if (!te.isGLTFRenderMaterialReady()) return true;
        const auto* pbr=te.getGLTFRenderMaterial();
        const auto pool=face.getPoolType();
        const auto rule=wornRule(te,pool==LLDrawPool::POOL_ALPHA,
            pool==LLDrawPool::POOL_ALPHA_MASK || pool==LLDrawPool::POOL_FULLBRIGHT_ALPHA_MASK);
        if (rule==0.f) return true;
        if (rule>1.f) return false;
        const auto* texture=face.getTexture(pbr ? LLRender::BASECOLOR_MAP : LLRender::DIFFUSE_MAP);
        if (!texture || texture->isMissingAsset() || !texture->hasGLTexture()) return true;
        if (pbr && (pbr->mTextureId[LLGLTFMaterial::GLTF_TEXTURE_INFO_BASE_COLOR].isNull() ||
                    texture->getID()!=pbr->mTextureId[LLGLTFMaterial::GLTF_TEXTURE_INFO_BASE_COLOR])) return true;
        const auto* image=texture->getGLTexture();
        if (!image || image->getTarget()!=LLTexUnit::TT_TEXTURE) return true;
        if (image->isFullyTransparent()) return false;
        if (!own || te.getTexGen()!=LLTextureEntry::TEX_GEN_DEFAULT || image->getComponents()!=4) return true;
        surface.texture=texture->getTexName();
        surface.cutoff=rule;
        if (face.mTextureMatrix)
        {
            const auto& m=face.mTextureMatrix->mMatrix;
            surface.xx=m[0][0]; surface.xy=m[1][0]; surface.x0=m[3][0];
            surface.yx=m[0][1]; surface.yy=m[1][1]; surface.y0=m[3][1];
        }
        else if (!pbr)
            surface.legacy(te.getScaleS(),te.getScaleT(),te.getRotation(),te.getOffsetS(),te.getOffsetT());
        if (pbr)
        {
            const auto& t=pbr->mTextureTransform[LLGLTFMaterial::GLTF_TEXTURE_INFO_BASE_COLOR];
            surface.khr(t.mScale[0],t.mScale[1],t.mRotation,t.mOffset[0],t.mOffset[1]);
        }
        return true;
    }

    const Selection* select(const LLVolume& mesh,S32 face,const LLVolumeFace& f)
    {
        const auto& id=mesh.getParams().getSculptID();
        if (id.isNull()) return nullptr;
        const Key key{id,mesh.getSculptLevel(),face,f.mNumVertices,f.mNumIndices,
                      reinterpret_cast<std::uintptr_t>(f.mPositions),
                      reinterpret_cast<std::uintptr_t>(f.mIndices)};
        if (auto it=cache.find(key);it!=cache.end())
        {
            it->second.age=frame;
            return &it->second.selection;
        }
        if (builds>=buildLimit || cache.size()>=cacheLimit) return nullptr;
        ++builds;
        Selection part;
        if (!part.build(f.mNumIndices,f.mNumVertices,[&](U32 j,U16& i,Point& p) {
            i=f.mIndices[j];
            if (i>=f.mNumVertices) return false;
            std::copy_n(f.mPositions[i].getF32ptr(),3,p.begin());
            return true;
        })) return nullptr;
        return &cache.emplace(key,Entry{part,frame}).first->second.selection;
    }

    const float* transform(LLVOAvatar& avatar,const LLMeshSkinInfo& skin,
                           const LLVOAvatar::MatrixPaletteCache* palette,U32 j)
    {
        if (j>=transforms.size() || j>=skin.mInvBindMatrix.size()) return nullptr;
        if (!ready[j])
        {
            LLMatrix4a m;
            if (palette) m=palette->mMatrixPalette[j];
            else
            {
                if (!skin.mJointNumsInitialized || j>=skin.mJointNums.size()) return nullptr;
                const auto k=U32(skin.mJointNums[j]);
                if (k>=world.size()) return nullptr;
                if (!haveWorld[k])
                {
                    if (!pose::jointWorld(avatar.getJoint(S32(k)),world[k])) return nullptr;
                    haveWorld.set(k);
                }
                matMulUnsafe(skin.mInvBindMatrix[j],world[k],m);
            }
            matMulUnsafe(skin.mBindShapeMatrix,m,transforms[j]);
            ready.set(j);
        }
        return transforms[j].getF32ptr();
    }

    void volume(LLVOAvatar& avatar,LLViewerObject* obj,const LLViewerObject* root)
    {
        ++visited;
        auto* v=dynamic_cast<LLVOVolume*>(obj);
        if (!v || v->isDead() || v->isHUDAttachment() || v->mGLTFAsset ||
            v->isFlexibleFast() || v->isNoLOD() || !v->isMesh() ||
            (avatar.isControlAvatar() ? !v->isAnimatedObject() || v->getControlAvatar()!=&avatar :
             !wornLampPart(v,root))) return;
        const auto* d=v->mDrawable.get();
        const auto* mesh=v->getVolume();
        const auto* binding=v->getSkinInfo();
        if (!d || d->isDead() || d->isNew() || !mesh || !mesh->isMeshAssetLoaded() ||
            d->isState(LLDrawable::INVISIBLE | LLDrawable::FORCE_INVISIBLE) ||
            bool(d->isState(LLDrawable::RIGGED))!=bool(binding) ||
            (!binding && !v->isSkinInfoUnavaliable())) return;
        const LLVOAvatar::MatrixPaletteCache* palette=nullptr;
        const size_t sourceJoints=binding ? binding->mJointNames.size() : 1;
        size_t joints=1;
        const bool stable=own && !v->mIsLocalMesh && !mesh->isUnique();
        if (binding)
        {
            if (stable && binding->mMeshID!=mesh->getParams().getSculptID()) return;
            joints=std::min(sourceJoints,transforms.size());
            if (own && (!joints || binding->mInvBindMatrix.size()<joints)) return;
            const auto& current=avatar.mMatrixPaletteCache;
            auto it=current.find(binding->mHash);
            if (it!=current.end() && it->second.mFrame==gFrameCount &&
                it->second.mMatrixPalette.size()==joints) palette=&it->second;
            ready.reset();
        }
        else
        {
            if (!pose::rigidTransform(*v,*d,rigid)) return;
        }
        const S32 count=mesh->getNumVolumeFaces();
        if (count<=0 || count>d->getNumFaces() || count>v->getNumTEs()) return;
        for (S32 i=0;i<count && (own || patches<patchLimit);++i)
        {
            const auto* face=d->getFace(i);
            const auto* te=v->getTE(U8(i));
            if (!face || !te || face->getTEOffset()!=i) continue;
            if (!faceVisible(*te)) continue;
            WornSurface surface;
            if (!wornSurface(*face,*te,surface)) continue;
            const auto& f=mesh->getVolumeFace(i);
            if (f.mNumVertices<1 || f.mNumVertices>65536 || f.mNumVertices>f.mNumAllocatedVertices ||
                f.mNumIndices<3 || f.mNumIndices>393216 || !f.mIndices || !f.mPositions ||
                (binding && (face->mAvatar!=&avatar || face->mSkinInfo.get()!=binding)))
                continue;
            // A valid lower LOD may have LLVolume's NoGeometry sentinel
            // on this material slot. It can consume a fit, never create one.
            const bool omitted=stable && f.mNumVertices==1 && f.mNumIndices==3 &&
                               !(f.mIndices[0]|f.mIndices[1]|f.mIndices[2]);
            if (!omitted && (f.mNumVertices<3 || (binding && !f.mWeights))) continue;
            const auto matrix=[&](U32 k) -> const float* {
                if (k>=joints) return nullptr;
                return binding ? transform(avatar,*binding,palette,k) : rigid.data();
            };
            if (own)
            {
                const auto read=[&](U16 j,Fitted::Bind& dst) {
                    if (omitted || j>=f.mNumVertices) return false;
                    std::copy_n(f.mPositions[j].getF32ptr(),3,dst.position.begin());
                    // Raw coordinates always follow the chosen LOD, even
                    // when the outfit is opaque at first publication.
                    if (f.mTexCoords) dst.uv={f.mTexCoords[j].mV[0],f.mTexCoords[j].mV[1]};
                    else dst.uv={std::numeric_limits<float>::quiet_NaN(),0.f};
                    if (binding)
                    {
                        pose::Vertex input;
                        if (!pose::unpackInfluences(f.mWeights[j],sourceJoints,input))
                            return false;
                        dst.joints=input.joints;
                        dst.weights=input.weights;
                    }
                    return true;
                };
                fitted.append(*mesh,i,f,stable,binding ? U32(joints) : 0u,
                              positions,indices,read,matrix,&worn,surface);
                continue;
            }
            // Crowd shells join unrelated extremal points. Interpolating
            // their UV seams would cut holes through opaque clothing.
            const auto skinPoint=[&](U16 j,Point& out) {
                if (j>=f.mNumVertices) return false;
                pose::Vertex input;
                if (binding && !pose::unpackInfluences(f.mWeights[j],sourceJoints,input))
                    return false;
                return skin(f.mPositions[j].getF32ptr(),input,matrix,out);
            };
            const auto* part=select(*mesh,i,f);
            if (!part || patches+part->patches>patchLimit ||
                !part->emit(positions,indices,skinPoint)) continue;
            patches+=part->patches;
        }
    }

    void linkset(LLVOAvatar& avatar,LLViewerObject* root)
    {
        if (!root || root->isDead()) return;
        volume(avatar,root,root);
        for (const auto& child:root->getChildren())
        {
            if (full()) break;
            volume(avatar,child.get(),root);
        }
    }

    bool fallback(LLVOAvatar& avatar)
    {
        const auto& origin=avatar.getPositionAgent();
        if (!bounded(origin[0]) || !bounded(origin[1]) || !bounded(origin[2])) return false;
        const auto first=U32(positions.size());
        constexpr float radius[]={.16f,.24f,.83f};
        for (U32 j=0;j<Selection::points;++j)
        {
            Point p;
            for (U32 k=0;k<3;++k)
            {
                const float t=j<8 ? (j&(1u<<k) ? .56f : -.56f) :
                    (j==8+2*k ? -1.f : j==9+2*k ? 1.f : 0.f);
                p[k]=origin[k]+radius[k]*t;
            }
            positions.push_back(p);
        }
        Selection::shell(indices,first);
        return true;
    }

public:
    Positions positions;
    Indices indices;
    WornStream worn;
    void begin()
    {
        ++frame;
        builds=0;
        fitted.begin();
        worn.begin();
        work=0;
        positions.clear();
        indices.clear();
        if (cache.size()>=cacheLimit-buildLimit)
            std::erase_if(cache,[&](const auto& pair){ return frame-pair.second.age>2; });
    }
    void clear()
    {
        cache.clear();
        classic.clear();
        fitted.clear();
        begin();
        Positions{}.swap(positions);
        Indices{}.swap(indices);
        worn={};
    }
    bool append(LLVOAvatar& avatar)
    {
        if (!on_main_thread() || avatar.isDead() || avatar.isUIAvatar() || work>=1024) return false;
        const auto start=indices.size();
        own=avatar.isSelf() && !avatar.isControlAvatar();
        const auto body=avatar.isControlAvatar() ? BodyVisibility{} : BodyVisibility::read(avatar);
        ++work;
        if (work<=avatarLimit)
        {
            visited=patches=0;
            haveWorld.reset();
            if (avatar.isControlAvatar())
            {
                if (auto* control=dynamic_cast<LLControlAvatar*>(&avatar))
                    linkset(avatar,control->mRootVolp);
            }
            else
            {
                const auto missing=own ? classic.append(avatar,body,positions,indices) : body;
                // Only substitute a visible section whose reduction failed.
                // Worn meshes are independently eligible even if every
                // system mesh is hidden or the skeleton cannot be read.
                const auto sections=missing.sections();
                if (sections.indices() && !llcomposite::appendPerson(avatar,positions,indices,sections) && missing.whole())
                    fallback(avatar);
                for (const auto& entry:avatar.mAttachmentPoints)
                {
                    const auto* point=entry.second;
                    if (!point || point->getIsHUDAttachment()) continue;
                    for (const auto& root:point->mAttachedObjects)
                    {
                        if (full()) break;
                        linkset(avatar,root.get());
                    }
                    if (full()) break;
                }
            }
        }
        else if (body.whole()) fallback(avatar);
        // Never invent a whole wearer for a hidden, deferred or empty part.
        // A successful range must have geometry for the bounds walk.
        return indices.size()!=start;
    }
};
}
