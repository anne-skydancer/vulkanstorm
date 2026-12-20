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

    // Return only the sections still needing an articulated substitute.
    // An empty successful outfit is distinct from a failed fit.
    BodyVisibility append(LLVOAvatar& avatar,BodyVisibility body,Positions& positions,Indices& indices)
    {
        using namespace LLAvatarAppearanceDefines;
        if (!on_main_thread() || !avatar.isSelf() || avatar.isDead() || avatar.isControlAvatar() ||
            avatar.isUIAvatar() || !avatar.isBuilt() || avatar.mIsDummy || !avatar.mJellyAnims.empty() ||
            !avatar.getRootJoint()) return body;
        if (wearer!=avatar.getID()) { clear(); wearer=avatar.getID(); }

        // Only visit the viewer's selected groups. A hidden group must
        // never turn a valid fit of another section into a whole person.
        for (int i=0;i<MESH_ID_NUM_INDICES;++i)
        {
            const auto id=EMeshIndex(i);
            if (!body.has(id)) continue;
            const auto* group=avatar.getMeshLODGroup(id);
            if (!group || !group->isMeshVisible()) continue;
            for (auto* mesh:group->mMeshParts)
            {
                if (!mesh || !mesh->getValid()) continue;
                if (mesh->getMeshID()!=i) break;
                const auto first=positions.size(), base=indices.size();
                if (!mesh->isMeshVisible() || emit(*mesh,recipes[i],positions,indices))
                    body.visible&=~BodyVisibility::bit(id);
                else
                {
                    positions.resize(first);
                    indices.resize(base);
                }
                break;
            }
        }
        return body;
    }
};
}
