// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "render_extract/body_source.h"
#include "llmeshoptimizer.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace llproxy
{
// One display-thread owner. The active LOD of each built-in avatar mesh
// owns one index recipe. Morphs and palettes are always read afresh.
class Classic
{
    struct Recipe
    {
        const LLPolyMeshSharedData* topology=nullptr;
        const LLPolyFace* faces=nullptr;
        U32 count=0, triangles=0;
        std::vector<U16> source, indices;

        bool select(LLPolyMesh& mesh)
        {
            const U32 nv=mesh.getNumVertices();
            const auto nf=mesh.getNumFaces();
            if (!nv || nv>65536 || nf<=8 || nf>131072 || !mesh.getFaces()) return false;
            if (topology==mesh.getSharedData() && faces==mesh.getFaces() &&
                count==nv && triangles==U32(nf)) return !indices.empty();

            const auto* coords=mesh.getCoords();
            for (U32 j=0;j<nv;++j)
            {
                const auto* p=coords[j].getF32ptr();
                if (!bounded(p[0]) || !bounded(p[1]) || !bounded(p[2])) return false;
            }
            std::vector<U16> input;
            input.reserve(3u*nf);
            for (S32 i=0;i<nf;++i)
                for (S32 id:mesh.getFaces()[i])
                {
                    if (id<0 || U32(id)>=nv) return false;
                    input.push_back(U16(id));
                }
            std::vector<U16> reduced(input.size());
            const U32 goal=std::max(8u,U32(nf)/3u);
            const U64 n=LLMeshOptimizer::simplify(reduced.data(),input.data(),input.size(),
                coords,nv,sizeof(LLVector4a),3u*goal,1.f,false,nullptr);
            // An irreducible topology stays ineligible until the LOD changes.
            // Never substitute the original triangle stream.
            Recipe next;
            next.topology=mesh.getSharedData();
            next.faces=mesh.getFaces();
            next.count=nv;
            next.triangles=U32(nf);
            if (n && !(n%3) && n<input.size())
            {
                std::vector<S32> local(nv,-1);
                next.indices.reserve(size_t(n));
                for (size_t j=0;j<n;++j)
                {
                    const U16 id=reduced[j];
                    if (id>=nv) return false;
                    if (local[id]<0)
                    {
                        local[id]=S32(next.source.size());
                        next.source.push_back(id);
                    }
                    next.indices.push_back(U16(local[id]));
                }
            }
            *this=std::move(next);
            return !indices.empty();
        }
    };

    std::array<Recipe,LLAvatarAppearanceDefines::MESH_ID_NUM_INDICES> recipes;
    LLUUID wearer;

    static bool emit(LLAvatarJointMesh& joint,Recipe& recipe,Positions& positions,Indices& indices)
    {
        auto* mesh=joint.getMesh();
        if (!mesh || !mesh->getSharedData() || !mesh->getCoords() ||
            !mesh->getNormals() || !mesh->getTexCoords()) return false;
        auto* reference=mesh->getReferenceMesh();
        if (!reference || !reference->getSharedData() ||
            mesh->getNumVertices()>reference->getNumVertices()) return false;
        const auto* weights=mesh->hasWeights() ? mesh->getWeights() : nullptr;
        if (mesh->hasWeights() && !weights) return false;
        render_extract::MeshPart part;
        if (!render_extract::body_source::palette(joint,*mesh,part) || part.palette.empty() ||
            !recipe.select(*mesh) || positions.size()>std::numeric_limits<Index>::max()-recipe.source.size())
            return false;
        const auto transform=[&](U32 j) -> const float* {
            return j<part.palette.size() ? part.palette[j].data() : nullptr;
        };
        const Index first=Index(positions.size());
        for (const U16 i:recipe.source)
        {
            render_extract::Vertex input;
            if (weights)
            {
                // Classic packed weights interpolate two consecutive joints.
                const float w=weights[i];
                if (!bounded(w) || w<0 || w>=LL_CHARACTER_MAX_JOINTS_PER_MESH) return false;
                const U32 a=U32(w);
                const float t=w-float(a);
                const U32 b=t>0 && a+1<LL_CHARACTER_MAX_JOINTS_PER_MESH ? a+1 : a;
                if (b>=part.palette.size()) return false;
                input.joints={a,b,0,0};
                input.weights={1.f-t,t,0,0};
            }
            const auto* p=mesh->getCoords()[i].getF32ptr();
            Point q;
            if (!bounded(p[0]) || !bounded(p[1]) || !bounded(p[2]) ||
                !skin(p,input,transform,q) || !bounded(q[0]) || !bounded(q[1]) || !bounded(q[2]))
                return false;
            positions.push_back(q);
        }
        for (U16 i:recipe.indices) indices.push_back(first+i);
        return true;
    }

public:
    void clear()
    {
        recipes={};
        wearer.setNull();
    }

    bool append(LLVOAvatar& avatar,Positions& positions,Indices& indices)
    {
        using namespace LLAvatarAppearanceDefines;
        if (!on_main_thread() || !avatar.isSelf() || avatar.isDead() || avatar.isControlAvatar() ||
            avatar.isUIAvatar() || !avatar.isBuilt() || avatar.mIsDummy || !avatar.mJellyAnims.empty() ||
            !avatar.getRootJoint() || !avatar.mTEImages || avatar.getNumTEs()<=TEX_HAIR_BAKED) return false;
        if (wearer!=avatar.getID()) { clear(); wearer=avatar.getID(); }

        // Same first-valid LOD per joint and baked visibility as captureBody.
        std::array<LLAvatarJointMesh*,MESH_ID_NUM_INDICES> selected{};
        std::vector<LLJoint*> pending{avatar.getRootJoint()};
        for (size_t i=0;i<pending.size();++i)
        {
            auto* node=dynamic_cast<LLAvatarJoint*>(pending[i]);
            if (!node || pending.size()+node->mChildren.size()>4096) return false;
            pending.insert(pending.end(),node->mChildren.begin(),node->mChildren.end());
            for (auto* mesh:node->mMeshParts)
            {
                if (!mesh || !mesh->getValid()) continue;
                const auto id=mesh->getMeshID();
                if (id<0 || id>=MESH_ID_NUM_INDICES || selected[id]) return false;
                selected[id]=mesh;
                break;
            }
        }
        const size_t start=positions.size(), base=indices.size();
        const auto add=[&](EMeshIndex id,ETextureIndex baked) {
            if (avatar.getNumTEs()<=baked || !avatar.getTEImage(U8(baked))) return false;
            if (!avatar.isTextureVisible(baked)) return true;
            return selected[id] && emit(*selected[id],recipes[id],positions,indices);
        };
        if (add(MESH_ID_HEAD,TEX_HEAD_BAKED) && add(MESH_ID_UPPER_BODY,TEX_UPPER_BAKED) &&
            add(MESH_ID_LOWER_BODY,TEX_LOWER_BAKED) && add(MESH_ID_EYEBALL_LEFT,TEX_EYES_BAKED) &&
            add(MESH_ID_EYEBALL_RIGHT,TEX_EYES_BAKED) && add(MESH_ID_EYELASH,TEX_HEAD_BAKED) &&
            add(MESH_ID_HAIR,TEX_HAIR_BAKED) && (!avatar.isWearingWearableType(LLWearableType::WT_SKIRT) ||
            add(MESH_ID_SKIRT,TEX_SKIRT_BAKED)) && indices.size()>base) return true;
        positions.resize(start);
        indices.resize(base);
        return false;
    }
};
}
